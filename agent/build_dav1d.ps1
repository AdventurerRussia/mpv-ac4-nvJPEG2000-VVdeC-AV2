param(
    [switch]$Force
)

$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'env.ps1')

$version = '1.6.0'
$archiveName = "dav1d-$version.tar.gz"
$archivePath = Join-Path $projectRoot "downloads\$archiveName"
$sourcePath = Join-Path $projectRoot "src\dav1d-$version"
$buildPath = Join-Path $projectRoot 'tmp\dav1d-build'
$url = "https://code.videolan.org/videolan/dav1d/-/archive/$version/$archiveName"
$expectedSha256 = 'E3793E721F13318E5793F6C6D38DD4584A53870B24A39AF76F1AD2CB2C6D294A'

New-Item -ItemType Directory -Path (Split-Path -Parent $archivePath) -Force | Out-Null
if (-not (Test-Path -LiteralPath $archivePath -PathType Leaf)) {
    Write-Host "Downloading dav1d $version..." -ForegroundColor Cyan
    Invoke-WebRequest -Uri $url -OutFile $archivePath -UseBasicParsing
}

$actualSha256 = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash.ToUpperInvariant()
if ($actualSha256 -ne $expectedSha256) {
    throw "dav1d archive SHA-256 mismatch. Expected $expectedSha256, got $actualSha256."
}

if (-not (Test-Path -LiteralPath (Join-Path $sourcePath 'meson.build') -PathType Leaf)) {
    $extractCommand = "rm -rf /r/src/dav1d-$version /r/src/dav1d-$version-* && tar -xzf /r/downloads/$archiveName -C /r/src"
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'msys.ps1') $extractCommand
    if ($LASTEXITCODE -ne 0) {
        throw "Could not extract dav1d $version (exit $LASTEXITCODE)."
    }
}

if (-not (Test-Path -LiteralPath (Join-Path $sourcePath 'meson.build') -PathType Leaf)) {
    throw "Extracted dav1d source was not found at $sourcePath."
}

if ($Force -and (Test-Path -LiteralPath $buildPath -PathType Container)) {
    Remove-Item -LiteralPath $buildPath -Recurse -Force
}

$buildCommand = @"
export PKG_CONFIG_PATH=/r/install/lib/pkgconfig:`$PKG_CONFIG_PATH
rm -rf /r/tmp/dav1d-build
meson setup /r/tmp/dav1d-build /r/src/dav1d-$version --prefix=/r/install --buildtype=release -Ddefault_library=static -Denable_tools=false -Denable_tests=false -Denable_examples=false -Denable_docs=false
meson compile -C /r/tmp/dav1d-build
meson install -C /r/tmp/dav1d-build
test "`$(pkg-config --modversion dav1d)" = "$version"
test -f /r/install/lib/libdav1d.a
"@.Trim().Replace("`r`n", ' && ')

Write-Host "Building dav1d $version (static, AVX2/AVX-512 runtime dispatch enabled)..." -ForegroundColor Cyan
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'msys.ps1') $buildCommand
if ($LASTEXITCODE -ne 0) {
    throw "dav1d $version build/install failed (exit $LASTEXITCODE)."
}

Write-Host "PASS: dav1d $version is installed under R:\install." -ForegroundColor Green
