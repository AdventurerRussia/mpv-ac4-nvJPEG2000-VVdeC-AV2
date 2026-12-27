$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$cudaPath = Join-Path $projectRoot 'src\mpv\video\out\hwdec\hwdec_cuda.c'
$d3d11Path = Join-Path $projectRoot 'src\mpv\video\out\hwdec\hwdec_cuda_d3d11.c'
$workDir = Join-Path $projectRoot 'tmp\t86_cuda_d3d11'
New-Item -ItemType Directory -Force -Path $workDir | Out-Null

$cudaText = Get-Content -Raw -LiteralPath $cudaPath
$d3d11Text = Get-Content -Raw -LiteralPath $d3d11Path

$ptx = [regex]::Match($cudaText, '(?s)static const char xyz12_to_rgba64_ptx\[\].*?\n    "DONE: ret; \}\\n";')
$prep = [regex]::Match($cudaText, '(?s)static int prepare_xyz12_to_rgba64\(.*?\n\}')
$map = [regex]::Match($cudaText, '(?s)static int mapper_map\(.*?\n\}')
$extInit = [regex]::Match($d3d11Text, '(?s)static bool cuda_ext_d3d11_init\(.*?\n\}')
$init = [regex]::Match($d3d11Text, '(?s)static bool cuda_d3d11_init\(.*?\n\}')

if (-not ($ptx.Success -and $prep.Success -and $map.Success -and $extInit.Success -and $init.Success)) {
    throw 'Failed to extract production functions from hwdec_cuda.c / hwdec_cuda_d3d11.c'
}

$incPath = Join-Path $workDir 'cuda_d3d11_audit_330_under_test.inc'
$incContent = ($ptx.Value, $prep.Value, $map.Value, $extInit.Value, $init.Value) -join "`n`n"
[System.IO.File]::WriteAllText($incPath, $incContent, [System.Text.UTF8Encoding]::new($false))

$exePath = '/r/tmp/t86_cuda_d3d11/test_t86_cuda_d3d11_audit_330.exe'
$cmd = "gcc -O1 -Wall -Wextra -I/r/tmp/t86_cuda_d3d11 -o $exePath /r/tests/test_t86_cuda_d3d11_audit_330.c && $exePath"
& powershell -ExecutionPolicy Bypass -File R:\agent\msys.ps1 $cmd
exit $LASTEXITCODE
