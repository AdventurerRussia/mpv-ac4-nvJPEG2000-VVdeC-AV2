$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$mpvRoot = Join-Path $projectRoot 'src\mpv'
$d3d11 = Join-Path $mpvRoot 'video\out\hwdec\hwdec_cuda_d3d11.c'
$cuda = Join-Path $mpvRoot 'video\out\hwdec\hwdec_cuda.c'
$ra = Join-Path $mpvRoot 'video\out\d3d11\ra_d3d11.c'
$header = Join-Path $mpvRoot 'video\out\d3d11\ra_d3d11.h'

foreach ($path in @($d3d11, $cuda, $ra, $header)) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required source file is missing: $path"
    }
}

$d3d11Text = Get-Content -Raw -LiteralPath $d3d11
$cudaText = Get-Content -Raw -LiteralPath $cuda
$raText = Get-Content -Raw -LiteralPath $ra
$headerText = Get-Content -Raw -LiteralPath $header
$d3d11Text = [regex]::Replace($d3d11Text, '(?s)/\*.*?\*/|//[^\r\n]*', '')
$cudaText = [regex]::Replace($cudaText, '(?s)/\*.*?\*/|//[^\r\n]*', '')
$raText = [regex]::Replace($raText, '(?s)/\*.*?\*/|//[^\r\n]*', '')
$failures = 0

function Check([bool]$condition, [string]$name, [string]$detail) {
    if ($condition) {
        Write-Host "[PASS] $name" -ForegroundColor Green
    } else {
        Write-Host "[FAIL] $name`: $detail" -ForegroundColor Red
        $script:failures++
    }
}

# F1: verify the ownership contract at both declaration and implementation.
Check ($headerText -match 'refcounted and must be released by the caller') `
    '31-01 RA documents refcounted D3D11 handles' 'ownership contract is missing'
Check ($raText -match 'ID3D11Resource_AddRef\(tex_p->res\)' -and
       $raText -match 'ID3D11Device_AddRef\(p->dev\)') `
    '31-02 RA getters AddRef returned handles' 'one or both getters do not AddRef'
Check ($d3d11Text -match 'ID3D11Resource_Release\(resource\)' -and
       $d3d11Text -match 'ID3D11Device_Release\(device\)') `
    '31-03 interop releases getter references' 'a returned D3D11 reference is not released'
Check ($d3d11Text -match 'MiscFlags\s*=\s*D3D11_RESOURCE_MISC_SHARED') `
    '31-04 D3D11 interop texture keeps the shared-resource flag' 'shared flag is missing from the registered texture'

# F2: mapper_map must turn callback failures into errors and close a resource
# that was successfully waited/mapped before a copy failure.
Check ($cudaText -match 'if \([^\r\n]*!p_owner->ext_wait\(mapper, n\)\)\s*\{\s*ret\s*=\s*-1;') `
    '31-05 ext_wait failure is propagated' 'ext_wait failure can leave ret == 0'
Check ($cudaText -match 'cuMemcpy2DAsync\([^\r\n]+\r?\n\s*if \(ret < 0\)\s*\{\s*if \(p_owner->ext_signal\)\s*p_owner->ext_signal\(mapper, n\);') `
    '31-06 mapped plane is released on mapper error' 'error path does not call ext_signal for the active plane'

# F3: cleanup in the D3D11 init routine must be reachable. Partial mapper
# initialization is later reclaimed by ra_hwdec_mapper_free(), but the init
# routine itself must not contain a dead cleanup block.
Check (-not ($d3d11Text -match 'return true;\s*\r?\n\s*if \(ed3d->mapped\)')) `
    '31-07 D3D11 init has no unreachable cleanup block' 'cleanup remains after return true'
Check ($d3d11Text -match 'error_device:[\s\S]{0,500}cuGraphicsUnregisterResource' -and
       $d3d11Text -match 'error_device:[\s\S]{0,700}talloc_free\(ed3d\)') `
    '31-08 D3D11 init cleans registration and private state on failure' 'error path is incomplete'

# The follow-up audit found cleanup errors beyond the successful render path.
Check ($d3d11Text -match 'if \(result == CUDA_SUCCESS \|\| unmapped\)\s*ed3d->mapped = false;' -and
       $d3d11Text -match 'if \(ed3d->mapped && !cuda_ext_d3d11_unmap\(mapper, n, true\)\)') `
    '31-09 Failed D3D11 unmap can be retried' 'the mapped state is lost or the next frame cannot retry'
Check ($cudaText -match 'if \(copy_attempted && p_owner->do_full_sync\)[\s\S]{0,250}cuStreamSynchronize[\s\S]{0,100}mp_image_unrefp') `
    '31-10 Earlier CUDA copies drain before the source is released' 'an incomplete copy can outlive the mapper reference'
$mapperUninitMatch = [regex]::Match($cudaText, '(?s)static void mapper_uninit\(.*?\n\}')
$mapperUninitText = $mapperUninitMatch.Value
Check ($mapperUninitMatch.Success -and
       $mapperUninitText -match 'bool cuda_current = CHECK_CU\(cu->cuCtxPushCurrent\(p->display_ctx\)\) >= 0;' -and
       $mapperUninitText -match 'ext_uninit\(mapper, n, cuda_current\);' -and
       $mapperUninitText -match 'if \(cuda_current\)\s*\{\s*if \(p->xyz12_buffer\)' -and
       $mapperUninitText -match 'if \(cuda_current\)\s*CHECK_CU\(cu->cuCtxPopCurrent' -and
       $d3d11Text -match 'if \(cuda_current && ed3d && ed3d->cu_res\)') `
    '31-11 Teardown honors the CUDA context push result' 'cleanup can operate on the previous context'

Write-Host "T31 summary: $failures failure(s)" -ForegroundColor $(if ($failures -eq 0) { 'Green' } else { 'Red' })
exit ([int]($failures -ne 0))
