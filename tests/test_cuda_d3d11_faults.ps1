$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$source = Join-Path $root 'src\mpv\video\out\hwdec\hwdec_cuda_d3d11.c'
$harness = Join-Path $PSScriptRoot 'test_cuda_d3d11_faults.c'
$id = [guid]::NewGuid().ToString('N')
$stage = Join-Path $root "tmp\cuda-d3d11-faults-$id"
$prefix = '/r/tmp/cuda-d3d11-faults-' + $id
$msys = Join-Path $root 'agent\msys.ps1'

New-Item -ItemType Directory -Path $stage -Force | Out-Null
try {
    # Compile the actual mapper implementations, not a local reimplementation.
    # Refuse to run if their section boundaries cannot be located exactly.
    $text = [IO.File]::ReadAllText($source)
    $types = $text.IndexOf('struct ext_d3d11 {')
    $init = $text.IndexOf('static bool cuda_ext_d3d11_init(')
    $start = $text.IndexOf('static bool cuda_ext_d3d11_unmap(')
    $end = $text.IndexOf('static bool cuda_d3d11_check(')
    if ($types -lt 0 -or $init -le $types -or $start -le $init -or $end -le $start) {
        throw 'Cannot locate production CUDA-D3D11 test sections'
    }
    $functions = $text.Substring($types, $init - $types) + $text.Substring($start, $end - $start)
    [IO.File]::WriteAllText((Join-Path $stage 'cuda_d3d11_under_test.inc'), $functions)
    Copy-Item -LiteralPath $harness -Destination (Join-Path $stage 'harness.c')

    $compile = "gcc -std=c11 -Wall -Wextra -Werror -o $prefix/harness.exe $prefix/harness.c"
    & powershell -NoProfile -ExecutionPolicy Bypass -File $msys $compile
    if ($LASTEXITCODE -ne 0) { throw "CUDA-D3D11 fault harness compilation failed: $LASTEXITCODE" }
    & (Join-Path $stage 'harness.exe')
    if ($LASTEXITCODE -ne 0) { throw "CUDA-D3D11 fault harness failed: $LASTEXITCODE" }
} finally {
    if (Test-Path -LiteralPath $stage) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}
