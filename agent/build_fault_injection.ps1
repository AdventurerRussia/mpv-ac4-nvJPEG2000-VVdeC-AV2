param(
    [ValidateSet('Faults', 'ThreadIds')]
    [string]$Mode = 'Faults',
[ValidateSet('None', 'R4', 'R5', 'R9', 'R10', 'R12')]
    [string]$Mutation = 'None'
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')
$root = Split-Path -Parent $PSScriptRoot
$source = 'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.c'
$object = 'R:\src\ffmpeg-upstream\libavcodec\nvjpeg2kdec.o'
$builtDll = 'R:\src\ffmpeg-upstream\libavcodec\avcodec-63.dll'
$outputDirectory = Join-Path $root 'tests\results\fault_injection\bin'
$outputDll = Join-Path $outputDirectory 'avcodec-63.dll'
$tmp = Join-Path 'R:\tmp' ("fault-build-{0}" -f [guid]::NewGuid().ToString('N'))
$makefile = Join-Path $tmp 'fault-injection.mk'
$overlaySource = Join-Path $tmp 'nvjpeg2kdec.c'
$sourceBackup = Join-Path $tmp 'nvjpeg2kdec.c.backup'
$sourceTime = (Get-Item -LiteralPath $source).LastWriteTimeUtc
$sourceHash = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
$objectExisted = Test-Path -LiteralPath $object -PathType Leaf
$dllExisted = Test-Path -LiteralPath $builtDll -PathType Leaf
$objectBackup = Join-Path $tmp 'nvjpeg2kdec.o'
$dllBackup = Join-Path $tmp 'avcodec-63.dll'
$make = Join-Path $PSScriptRoot 'msys.ps1'
$python = 'R:\msys64\ucrt64\bin\python.exe'
$overlayTool = Join-Path $PSScriptRoot 'fault_injection_overlay.py'
$utf8NoBom = [Text.UTF8Encoding]::new($false)

if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
    throw "Fault-injection source is missing: $source"
}
foreach ($required in @($python, $overlayTool)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Fault-injection build helper is missing: $required"
    }
}
New-Item -ItemType Directory -Path $tmp -Force | Out-Null
New-Item -ItemType Directory -Path $outputDirectory -Force | Out-Null
if ($objectExisted) { Copy-Item -LiteralPath $object -Destination $objectBackup -Force }
if ($dllExisted) { Copy-Item -LiteralPath $builtDll -Destination $dllBackup -Force }
Copy-Item -LiteralPath $source -Destination $sourceBackup -Force

try {
    & $python $overlayTool --source $source --output $overlaySource --mutation $Mutation
    if ($LASTEXITCODE -ne 0) {
        throw "Could not generate the temporary fault-injection source (exit $LASTEXITCODE)."
    }
    Copy-Item -LiteralPath $overlaySource -Destination $source -Force
    [IO.File]::WriteAllText($makefile, "override CFLAGS += -DNVJ2K_FAULT_INJECTION`n", $utf8NoBom)
    $item = Get-Item -LiteralPath $source
    $item.LastWriteTimeUtc = [DateTime]::UtcNow
    $msysMakefile = $makefile.Replace('\', '/') -replace '^R:', '/r'
    $command = "cd /r/src/ffmpeg-upstream && make -f Makefile -f '$msysMakefile' libavcodec/nvjpeg2kdec.o libavcodec/avcodec-63.dll"
    Write-Host "Building isolated NVJ2K_FAULT_INJECTION DLL ($Mode; mutation=$Mutation)..." -ForegroundColor Cyan
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $make $command | Out-Host
    $code = $LASTEXITCODE
    if ($code -ne 0) {
        throw "Fault-injection FFmpeg build failed with exit code $code."
    }
    if (-not (Test-Path -LiteralPath $builtDll -PathType Leaf)) {
        throw "Fault-injection build did not produce: $builtDll"
    }
    Copy-Item -LiteralPath $builtDll -Destination $outputDll -Force
    $binaryText = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($outputDll))
    if ($binaryText.IndexOf('NVJ2K_FI', [StringComparison]::Ordinal) -lt 0) {
        throw 'Built fault-injection DLL does not contain its NVJ2K_FI diagnostic marker.'
    }
    $hash = (Get-FileHash -LiteralPath $outputDll -Algorithm SHA256).Hash.ToLowerInvariant()
    Write-Host "Fault-injection DLL ready: $outputDll" -ForegroundColor Green
    Write-Host "SHA-256: $hash" -ForegroundColor Green
    Write-Output $outputDll
} finally {
    Copy-Item -LiteralPath $sourceBackup -Destination $source -Force
    if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $sourceHash) {
        throw 'Fault-injection build changed decoder source content; refusing to restore silently.'
    }
    (Get-Item -LiteralPath $source).LastWriteTimeUtc = $sourceTime
    if ($objectExisted) { Copy-Item -LiteralPath $objectBackup -Destination $object -Force }
    elseif (Test-Path -LiteralPath $object) { Remove-Item -LiteralPath $object -Force }
    if ($dllExisted) { Copy-Item -LiteralPath $dllBackup -Destination $builtDll -Force }
    elseif (Test-Path -LiteralPath $builtDll) { Remove-Item -LiteralPath $builtDll -Force }
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
