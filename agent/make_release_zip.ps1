param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$Version,
    [string]$OutputDir = ''
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')

# Direct packager calls must enforce the same source/provenance checks as the
# release preflight, before creating or replacing any archive or player files.
& (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_release_sources.ps1') -Mode Snapshot
if ($LASTEXITCODE -ne 0) { throw 'Release packaging blocked: source guard failed.' }
& (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build_provenance.ps1') -Mode Verify
if ($LASTEXITCODE -ne 0) { throw 'Release packaging blocked: build provenance check failed.' }

$PLAYER_DIR = 'R:\MPV PLAYER AC-4'
$MPV_BUILD_EXE = 'R:\mpv-build-cuda-short\mpv.exe'
$MPV_BUILD_DLL = 'R:\mpv-build-cuda-short\libmpv-2.dll'
$FFMPEG_BIN_DIR = 'R:\install\bin'
$RUNTIME_DIR = 'R:\msys64\ucrt64\bin'
$AUTOTUNE_SCRIPT = Join-Path $envProjectRoot 'mpv-ac4-repo\scripts\jpeg2000_autotune.lua'
$ZIP_NAME = "MPV-AC4-nvJPEG2000-Windows-$Version-x64.zip"
if (-not $OutputDir) { $OutputDir = 'R:\release_assets' }
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
$ZIP_PATH = Join-Path $OutputDir $ZIP_NAME
$INNER_DIR = 'MPV-AC4-nvJPEG2000-Windows-x64'
$STAGE_DIR = "R:\tmp\zip_stage_$Version"
$CANDIDATE_DIR = "R:\tmp\zip_candidates_$Version"

# Keep the archive universally readable by using ordinary ZIP/Deflate only.
# 7-Zip is the required primary compressor; ECT and AdvanceCOMP are optional
# post-optimizers whose results are accepted only after integrity validation.
$sevenZipCandidates = @(
    (Get-Command '7z.exe' -ErrorAction SilentlyContinue).Source,
    (Get-Command '7z' -ErrorAction SilentlyContinue).Source,
    'C:\Program Files\7-Zip\7z.exe',
    'C:\Program Files\7-Zip\7zz.exe'
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
if (-not $sevenZipCandidates) {
    throw '7-Zip is required for maximum standard Deflate ZIP packaging.'
}
$SEVENZIP = $sevenZipCandidates
$ECT = @(
    (Get-Command 'ect.exe' -ErrorAction SilentlyContinue).Source,
    (Get-Command 'ect' -ErrorAction SilentlyContinue).Source
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
$ADVPZIP = @(
    (Get-Command 'advzip.exe' -ErrorAction SilentlyContinue).Source,
    (Get-Command 'advzip' -ErrorAction SilentlyContinue).Source
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1

Write-Host "=== Building release archive: $ZIP_NAME ==="

# Clean staging
if (Test-Path $STAGE_DIR) { Remove-Item $STAGE_DIR -Recurse -Force }
New-Item -ItemType Directory -Path "$STAGE_DIR\$INNER_DIR" | Out-Null

# Empty placeholder dirs (required by packaging rules)
'fonts', 'mpv', 'scripts', 'script-opts', 'shaders' | ForEach-Object {
    New-Item -ItemType Directory -Path "$STAGE_DIR\$INNER_DIR\$_" | Out-Null
}

# Empty config placeholders in mpv/
'fonts.conf', 'input.conf' | ForEach-Object {
    New-Item -ItemType File -Path "$STAGE_DIR\$INNER_DIR\mpv\$_" | Out-Null
}

# Keep the portable archive's mpv.conf clean and self-contained while using a
# single Windows GPU path: D3D11VA first for ordinary codecs, then CUDA/NVDEC
# for codecs whose FFmpeg hardware config is CUDA-only. JPEG 2000 therefore
# keeps its NVIDIA decoder path while ordinary video uses D3D11VA by default.
# mpv automatically scans the executable-directory scripts folder, so the
# reviewed autotuner must not also be listed with script= (that would load it
# twice).
@'
# D3D11VA-first Windows hardware path; CUDA-only JPEG 2000 selects NVDEC.
vd=jpeg2000_nvjpeg
# Color hint for raw JPEG 2000 without JP2 color metadata: auto, container, or rgb.
# Keep this off globally; vd-lavc-o is forwarded to every FFmpeg decoder.
# vd-lavc-o=jp2_yuv_hint=auto
hwdec=d3d11va,nvdec
hwdec-codecs=all
vo=gpu-next
gpu-api=d3d11
gpu-context=d3d11
nvapi-power=auto
'@ | Set-Content -LiteralPath "$STAGE_DIR\$INNER_DIR\mpv\mpv.conf" -Encoding utf8

# Release packages must use the current build output. Falling back to the
# portable copy can silently put an older renderer in the new archive.
if (-not (Test-Path -LiteralPath $MPV_BUILD_EXE -PathType Leaf)) {
    throw "Release mpv build is missing: $MPV_BUILD_EXE. Build the player before packaging."
}
Copy-Item $MPV_BUILD_EXE "$STAGE_DIR\$INNER_DIR\mpv.exe" -Force
Copy-Item "$PLAYER_DIR\mpv.com" "$STAGE_DIR\$INNER_DIR\" -Force
Write-Host "  Copied: mpv.exe, mpv.com"

# Copy icons
Copy-Item "$PLAYER_DIR\mpv-icon.ico"     "$STAGE_DIR\$INNER_DIR\" -Force
Copy-Item "$PLAYER_DIR\mpv-document.ico" "$STAGE_DIR\$INNER_DIR\" -Force

# Copy installer scripts
Copy-Item "$PLAYER_DIR\installer" "$STAGE_DIR\$INNER_DIR\installer" -Recurse -Force

# The bundled Lua tuner/selector is a first-party part of this portable build.
# It is loaded by mpv/mpv.conf from the shared root scripts directory. JPEG
# 2000 files use its CUDA thread tuner; local ProRes files can select Vulkan
# Video before decoder initialization.
if (-not (Test-Path -LiteralPath $AUTOTUNE_SCRIPT)) {
    throw "JPEG 2000 autotuner script is missing: $AUTOTUNE_SCRIPT"
}
Copy-Item $AUTOTUNE_SCRIPT "$STAGE_DIR\$INNER_DIR\scripts\jpeg2000_autotune.lua" -Force
Write-Host "  Copied: scripts\jpeg2000_autotune.lua (JPEG 2000 tuner + ProRes Vulkan selector)"

# Copy base DLLs from player dir, then override with freshly built FFmpeg/decoder DLLs
$dlls = Get-ChildItem "$PLAYER_DIR" -Force | Where-Object { $_.Extension -eq '.dll' }
foreach ($dll in $dlls) {
    Copy-Item $dll.FullName "$STAGE_DIR\$INNER_DIR\" -Force
    $currentRuntimeDll = Join-Path $FFMPEG_BIN_DIR $dll.Name
    if (Test-Path -LiteralPath $currentRuntimeDll -PathType Leaf) {
        Copy-Item -LiteralPath $currentRuntimeDll -Destination "$STAGE_DIR\$INNER_DIR\$($dll.Name)" -Force
    }
}
# Keep the public libmpv API in step with the freshly built player.
if (-not (Test-Path -LiteralPath $MPV_BUILD_DLL -PathType Leaf)) {
    throw "Release libmpv build is missing: $MPV_BUILD_DLL. Build the player before packaging."
}
Copy-Item -LiteralPath $MPV_BUILD_DLL -Destination "$STAGE_DIR\$INNER_DIR\libmpv-2.dll" -Force
$coreBuildDlls = @(
    'avcodec-63.dll', 'avdevice-63.dll', 'avfilter-12.dll', 'avformat-63.dll',
    'avutil-61.dll', 'swresample-7.dll', 'swscale-10.dll',
    'libvvdec.dll', 'nvjpeg2k_0.dll'
)
foreach ($dllName in $coreBuildDlls) {
    $builtDll = Join-Path $FFMPEG_BIN_DIR $dllName
    if (-not (Test-Path -LiteralPath $builtDll -PathType Leaf)) {
        throw "Required freshly built runtime DLL is missing: $builtDll"
    }
    Copy-Item $builtDll "$STAGE_DIR\$INNER_DIR\$dllName" -Force
}

# The autotuner uses the matching custom FFmpeg command line tools for its
# short CUDA probes. Bundle them beside mpv.exe so a clean host does not need
# a separate FFmpeg installation.
foreach ($toolName in 'ffmpeg.exe', 'ffprobe.exe') {
    $toolPath = Join-Path $FFMPEG_BIN_DIR $toolName
    if (-not (Test-Path -LiteralPath $toolPath)) {
        throw "Required autotuner helper is missing: $toolPath"
    }
    Copy-Item $toolPath "$STAGE_DIR\$INNER_DIR\$toolName" -Force
}
Write-Host "  Copied: ffmpeg.exe, ffprobe.exe"

# The CUDA-enabled mpv build links libcurl dynamically.  Include its UCRT64
# runtime dependencies so the portable archive starts on a clean Windows host.
$runtimeDlls = @(
    'libiconv-2.dll', 'libgcc_s_seh-1.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll',
    'libarchive-13.dll', 'libb2-1.dll', 'liblz4.dll',
    'libcurl-4.dll', 'libidn2-0.dll', 'libnghttp2-14.dll', 'libnghttp3-9.dll',
    'libngtcp2-16.dll', 'libngtcp2_crypto_ossl-0.dll', 'libpsl-5.dll',
    'libssh2-1.dll', 'libzstd.dll', 'libcrypto-3-x64.dll', 'libssl-3-x64.dll'
)
foreach ($name in $runtimeDlls) {
    $source = Join-Path $RUNTIME_DIR $name
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Required UCRT64 runtime DLL is missing: $source"
    }
    Copy-Item $source "$STAGE_DIR\$INNER_DIR\" -Force
}

# Resolve transitive UCRT64 dependencies of the executable and bundled DLLs.
# This prevents a clean-host startup failure when a new mpv build gains a
# dependency that was not present in the previous release.
$objdump = Join-Path $RUNTIME_DIR 'objdump.exe'
if (-not (Test-Path $objdump)) {
    $objdump = 'R:\msys64\ucrt64\bin\objdump.exe'
}
if (-not (Test-Path -LiteralPath $objdump -PathType Leaf)) {
    throw 'objdump.exe is required to resolve staged runtime imports.'
}
if (Test-Path $objdump) {
    $pending = [Collections.Generic.Queue[string]]::new()
    $missingRuntime = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    Get-ChildItem -LiteralPath "$STAGE_DIR\$INNER_DIR" -File -Force |
        Where-Object { $_.Extension -in @('.exe', '.dll') } |
        ForEach-Object { $pending.Enqueue($_.FullName) }
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    while ($pending.Count -gt 0) {
        $file = $pending.Dequeue()
        if (-not $seen.Add($file)) { continue }
        $imports = & $objdump -p $file 2>$null |
            Select-String 'DLL Name:\s+(.+)$' |
            ForEach-Object { $_.Matches[0].Groups[1].Value.Trim() }
        if ($LASTEXITCODE -ne 0) {
            throw "Could not inspect staged PE imports: $file (objdump exit $LASTEXITCODE)."
        }
        foreach ($import in $imports) {
            if ($import -match '^(api-ms-|KERNEL32|USER32|GDI32|ADVAPI32|SHELL32|OLE32|OLEAUT32|IMM32|VERSION|WINMM|AVRT|AVICAP32|DWMAPI|SHCORE|OPENGL32|CRYPT32|BCRYPT|IPHLPAPI|SECUR32|WLDAP32|WS2_32|SHLWAPI|XMLLITE|NTDLL|COMBASE)') { continue }
            $inStage = Join-Path "$STAGE_DIR\$INNER_DIR" $import
            if (Test-Path $inStage) { continue }
            $source = @(
                (Join-Path $FFMPEG_BIN_DIR $import),
                (Join-Path $RUNTIME_DIR $import)
            ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
            if ($source) {
                Copy-Item $source $inStage -Force
                $pending.Enqueue($inStage)
            } else {
                # A missing MinGW/FFmpeg/runtime DLL makes the portable player
                # fail before mpv can print a log. Treat those imports as a
                # packaging error instead of shipping a broken archive. This
                # specifically prevents libiconv-3/libiconv-2 mismatches.
                if ($import -match '^(lib|av|sw|lua|nvjpeg|zlib)') {
                    $missingRuntime.Add($import) | Out-Null
                } else {
                    Write-Warning "Unbundled system dependency: $import (required by $file)"
                }
            }
        }
    }
    if ($missingRuntime.Count -gt 0) {
        throw "Release staging has unresolved runtime DLL imports: $($missingRuntime -join ', ')"
    }
}
Write-Host "  Copied $($dlls.Count) DLLs"

$artifactCheck = Join-Path $PSScriptRoot 'check_release_artifacts.ps1'
& (Get-Command 'powershell.exe').Source '-NoProfile' '-ExecutionPolicy' 'Bypass' '-File' $artifactCheck `
    '-Version' $Version `
    '-MpvPath' "$STAGE_DIR\$INNER_DIR\mpv.exe" `
    '-FfmpegPath' "$STAGE_DIR\$INNER_DIR\ffmpeg.exe" `
    '-FfprobePath' "$STAGE_DIR\$INNER_DIR\ffprobe.exe" `
    '-RuntimeDirectory' "$STAGE_DIR\$INNER_DIR" `
    '-IsolatedRuntime'
if ($LASTEXITCODE -ne 0) {
    throw 'The staged mpv/FFmpeg binaries do not match the versions documented for this release.'
}

# Check and update yt-dlp to latest version before packaging
if (Test-Path "$PLAYER_DIR\yt-dlp.exe") {
    Write-Host "=== Checking yt-dlp version ==="
    try {
        & "$PLAYER_DIR\yt-dlp.exe" -U
        $ytdlp_ver = (& "$PLAYER_DIR\yt-dlp.exe" --version).Trim()
        Write-Host "  yt-dlp version: $ytdlp_ver"
    }
    catch {
        Write-Host "  WARNING: Failed to auto-update yt-dlp: $_"
    }
    Copy-Item "$PLAYER_DIR\yt-dlp.exe" "$STAGE_DIR\$INNER_DIR\" -Force
    Write-Host "  Copied: yt-dlp.exe ($ytdlp_ver)"
}



# Validation: only the reviewed first-party autotuner Lua script is allowed;
# user scripts and non-empty placeholder configs remain forbidden.
Write-Host ""
Write-Host "=== Validation ==="
$allowedLua = Join-Path "$STAGE_DIR\$INNER_DIR" 'scripts\jpeg2000_autotune.lua'
$badLua = Get-ChildItem "$STAGE_DIR" -Recurse -File | Where-Object {
    $_.Extension -eq '.lua' -and $_.FullName -ne $allowedLua
}
$badConf = Get-ChildItem "$STAGE_DIR" -Recurse | Where-Object {
    $_.Extension -eq '.conf' -and $_.Length -gt 0 -and $_.Name -ne 'mpv.conf'
}
$badPdb = Get-ChildItem "$STAGE_DIR" -Recurse -Force | Where-Object { $_.Extension -eq '.pdb' }
$badGit = Get-ChildItem "$STAGE_DIR" -Recurse -Force | Where-Object { $_.Name -eq '.git' -or $_.Name -eq '.gitignore' }
$badTemp = Get-ChildItem "$STAGE_DIR" -Recurse -Force | Where-Object {
    $_.Name -match '^(DECODIR|cache|logs|tmp)$'
}
$nestedArchives = Get-ChildItem "$STAGE_DIR" -Recurse -File -Force | Where-Object {
    $_.Extension -in @('.zip', '.7z', '.rar')
}
if (-not (Test-Path -LiteralPath $allowedLua)) {
    throw 'The first-party JPEG 2000 autotuner was not staged.'
}
if ($badLua -or $badConf -or $badPdb -or $badGit -or $badTemp -or $nestedArchives) {
    Write-Host "WARNING: Forbidden files found:"
    $badLua | ForEach-Object { Write-Host "  $_" }
    $badConf | ForEach-Object { Write-Host "  $_ (non-empty config)" }
    $badPdb | ForEach-Object { Write-Host "  $_ (debug symbols)" }
    $badGit | ForEach-Object { Write-Host "  $_ (repository metadata)" }
    $badTemp | ForEach-Object { Write-Host "  $_ (temporary directory)" }
    $nestedArchives | ForEach-Object { Write-Host "  $_ (nested archive)" }
    throw 'Release staging contains forbidden files.'
}
else {
    Write-Host "  OK: only the reviewed JPEG 2000 autotuner is present; placeholder configs are empty"
}

$mpvConf = Get-Content "$STAGE_DIR\$INNER_DIR\mpv\mpv.conf" -Raw
foreach ($required in 'vd=jpeg2000_nvjpeg', 'hwdec=d3d11va,nvdec', 'hwdec-codecs=all',
                         'vo=gpu-next', 'gpu-api=d3d11', 'gpu-context=d3d11',
                         'nvapi-power=auto') {
    if ($mpvConf -notmatch [regex]::Escape($required)) {
        throw "Required setting missing from mpv.conf: $required"
    }
}
Write-Host "  OK: mpv.conf contains D3D11VA-first defaults with CUDA fallback; executable-directory scripts are auto-loaded"

# Check the DLLs that are required for a clean portable Windows launch.
$dllNames = (Get-ChildItem "$STAGE_DIR\$INNER_DIR\*.dll" -Force).Name
foreach ($requiredDll in 'libass-9.dll', 'libvvdec.dll') {
    if ($requiredDll -in $dllNames) {
        Write-Host "  OK: $requiredDll included"
    }
    else {
        throw "Required portable DLL missing from release archive: $requiredDll"
    }
}

$releaseGuard = Join-Path $PSScriptRoot 'check_release_decoder.ps1'
$guardArguments = @(
    '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $releaseGuard,
    '-RuntimeDirectory', 'R:\install\bin',
    '-StageDirectory', "$STAGE_DIR\$INNER_DIR"
)
$guardOutput = @(& (Get-Command 'powershell.exe').Source @guardArguments 2>&1)
$guardExit = $LASTEXITCODE
$guardOutput | ForEach-Object { Write-Host $_ }
if ($guardExit -ne 0) {
    throw 'Release preflight blocked the archive because fault-injection markers were found.'
}

Write-Host "  Total DLLs: $($dllNames.Count)"
Write-Host "  Inner dir contents:"
Get-ChildItem "$STAGE_DIR\$INNER_DIR" -Force | Select-Object Name, PSIsContainer | Format-Table -AutoSize

# Strip hidden attribute from all files in staging before compressing
Get-ChildItem "$STAGE_DIR\$INNER_DIR" -Recurse -Force | ForEach-Object {
    $_.Attributes = $_.Attributes -band (-bnot [System.IO.FileAttributes]::Hidden)
}

# Build and compare standard Deflate ZIP candidates.
if (Test-Path $CANDIDATE_DIR) { Remove-Item $CANDIDATE_DIR -Recurse -Force }
New-Item -ItemType Directory -Path $CANDIDATE_DIR -Force | Out-Null
$primaryZip = Join-Path $CANDIDATE_DIR 'primary-7zip.zip'
$ectZip = Join-Path $CANDIDATE_DIR 'ect-9.zip'
$advzipZip = Join-Path $CANDIDATE_DIR 'advzip.zip'

Write-Host "=== Compressing with 7-Zip Deflate maximum ==="
Push-Location $STAGE_DIR
try {
    & $SEVENZIP a -tzip -mm=Deflate -mx=9 -mfb=258 -mpass=15 $primaryZip "$INNER_DIR\*"
    if ($LASTEXITCODE -ne 0) { throw "7-Zip primary compression failed with exit code $LASTEXITCODE" }
}
finally {
    Pop-Location
}

function Get-ZipEntryNames([string]$Path) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [System.IO.Compression.ZipFile]::OpenRead($Path)
    try {
        return @($archive.Entries | ForEach-Object { $_.FullName } | Sort-Object)
    }
    finally {
        $archive.Dispose()
    }
}

$primaryEntries = Get-ZipEntryNames $primaryZip
$expectedPayload = @{}
$expectedArchiveEntries = @()
foreach ($sourceFile in (Get-ChildItem -LiteralPath "$STAGE_DIR\$INNER_DIR" -Recurse -File -Force)) {
    $relativePath = $sourceFile.FullName.Substring(("$STAGE_DIR\$INNER_DIR\").Length).Replace('\', '/')
    $entryName = "$INNER_DIR/$relativePath"
    $expectedArchiveEntries += $entryName
    $expectedPayload[$entryName] = [PSCustomObject]@{
        Length = $sourceFile.Length
        SHA256 = (Get-FileHash -LiteralPath $sourceFile.FullName -Algorithm SHA256).Hash
    }
}
foreach ($sourceDirectory in (Get-ChildItem -LiteralPath "$STAGE_DIR\$INNER_DIR" -Recurse -Directory -Force)) {
    $relativePath = $sourceDirectory.FullName.Substring(("$STAGE_DIR\$INNER_DIR\").Length).Replace('\', '/')
    $expectedArchiveEntries += "$INNER_DIR/$relativePath/"
}
$expectedArchiveEntries = @($expectedArchiveEntries | Sort-Object)
if (($primaryEntries -join "`n") -ne ($expectedArchiveEntries -join "`n")) {
    throw 'The primary ZIP entry list does not exactly match the validated staging directory.'
}

function Test-ZipCandidate([string]$Label, [string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    & $SEVENZIP t -tzip $Path | Out-Host
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "$Label produced an invalid ZIP and will be discarded."
        return $null
    }
    $entries = Get-ZipEntryNames $Path
    if (($entries -join "`n") -ne ($primaryEntries -join "`n")) {
        Write-Warning "$Label changed the archive structure and will be discarded."
        return $null
    }

    $archive = [System.IO.Compression.ZipFile]::OpenRead($Path)
    try {
        foreach ($entryName in $expectedPayload.Keys) {
            $entry = $archive.GetEntry($entryName)
            $expected = $expectedPayload[$entryName]
            if (-not $entry -or $entry.Length -ne $expected.Length) {
                Write-Warning "$Label changed or omitted payload file $entryName."
                return $null
            }
            $stream = $entry.Open()
            try {
                $sha256 = [System.Security.Cryptography.SHA256]::Create()
                try {
                    $actualHash = ([BitConverter]::ToString($sha256.ComputeHash($stream))).Replace('-', '')
                }
                finally {
                    $sha256.Dispose()
                }
            }
            finally {
                $stream.Dispose()
            }
            if ($actualHash -ne $expected.SHA256) {
                Write-Warning "$Label payload hash mismatch for $entryName."
                return $null
            }
        }
    }
    finally {
        $archive.Dispose()
    }
    $file = Get-Item -LiteralPath $Path
    [PSCustomObject]@{
        Label = $Label
        Path = $Path
        Bytes = $file.Length
    }
}

$candidates = @()
$primary = Test-ZipCandidate '7-Zip Deflate -mx=9' $primaryZip
if ($primary) { $candidates += $primary }

if ($ECT) {
    Write-Host "=== Trying ECT -9 ==="
    Copy-Item $primaryZip $ectZip -Force
    & $ECT -9 -zip $ectZip | Out-Host
    if ($LASTEXITCODE -eq 0) {
        $optimized = Test-ZipCandidate 'ECT -9' $ectZip
        if ($optimized) { $candidates += $optimized }
    }
}
else {
    Write-Host '  ECT not installed; skipping optional post-optimization.'
}

if ($ADVPZIP) {
    Write-Host "=== Trying AdvanceCOMP advzip -z -4 -i 50 ==="
    Copy-Item $primaryZip $advzipZip -Force
    & $ADVPZIP -z -4 -i 50 $advzipZip | Out-Host
    if ($LASTEXITCODE -eq 0) {
        $optimized = Test-ZipCandidate 'AdvanceCOMP -4' $advzipZip
        if ($optimized) { $candidates += $optimized }
    }
}
else {
    Write-Host '  AdvanceCOMP not installed; skipping optional post-optimization.'
}

if (-not $candidates) { throw 'No valid ZIP candidate was produced.' }
$winner = $candidates | Sort-Object Bytes, Label | Select-Object -First 1
$deliveryCandidate = Join-Path $OutputDir (".{0}.{1}.tmp" -f $ZIP_NAME, [guid]::NewGuid().ToString('N'))
$deliveryBackup = Join-Path $OutputDir (".{0}.{1}.bak" -f $ZIP_NAME, [guid]::NewGuid().ToString('N'))
Copy-Item -LiteralPath $winner.Path -Destination $deliveryCandidate
$final = Test-ZipCandidate "Selected $($winner.Label)" $deliveryCandidate
if (-not $final) {
    Remove-Item -LiteralPath $deliveryCandidate -Force -ErrorAction SilentlyContinue
    throw 'The selected release ZIP failed final validation; the previous release archive was preserved.'
}

$hadPreviousArchive = Test-Path -LiteralPath $ZIP_PATH -PathType Leaf
$previousArchiveMoved = $false
try {
    if ($hadPreviousArchive) {
        Move-Item -LiteralPath $ZIP_PATH -Destination $deliveryBackup
        $previousArchiveMoved = $true
    }
    Move-Item -LiteralPath $deliveryCandidate -Destination $ZIP_PATH
} catch {
    if (($previousArchiveMoved -or -not $hadPreviousArchive) -and (Test-Path -LiteralPath $ZIP_PATH -PathType Leaf)) {
        Remove-Item -LiteralPath $ZIP_PATH -Force
    }
    if ($previousArchiveMoved -and (Test-Path -LiteralPath $deliveryBackup -PathType Leaf)) {
        Move-Item -LiteralPath $deliveryBackup -Destination $ZIP_PATH
    }
    throw
}
if (Test-Path -LiteralPath $deliveryBackup -PathType Leaf) {
    try {
        Remove-Item -LiteralPath $deliveryBackup -Force
    } catch {
        Write-Warning "The new archive was installed, but the previous archive backup remains at $deliveryBackup."
    }
}

Write-Host ''
Write-Host '=== Compression comparison ==='
$candidates | Sort-Object Bytes | ForEach-Object {
    $mb = [math]::Round($_.Bytes / 1MB, 2)
    $saving = [math]::Round((1 - ($_.Bytes / $primary.Bytes)) * 100, 2)
    Write-Host ("  {0}: {1} MB ({2} bytes, {3}% vs 7-Zip primary)" -f $_.Label, $mb, $_.Bytes, $saving)
}
$size = [math]::Round($final.Bytes / 1MB, 2)
Write-Host "  Selected archive: $size MB"
Write-Host "  Path: $ZIP_PATH"

# Keep R:\MPV PLAYER AC-4 synchronized with the clean release payload. Keep a
# unique rollback copy until the replacement has been moved successfully.
$syncBackup = Join-Path 'R:\tmp' ("player_sync_old_{0}" -f [guid]::NewGuid().ToString('N'))
$hadPlayerDirectory = Test-Path -LiteralPath $PLAYER_DIR -PathType Container
$playerMovedToBackup = $false
try {
    if ($hadPlayerDirectory) {
        Move-Item -LiteralPath $PLAYER_DIR -Destination $syncBackup
        $playerMovedToBackup = $true
    }
    Move-Item -LiteralPath "$STAGE_DIR\$INNER_DIR" -Destination $PLAYER_DIR
} catch {
    if (($playerMovedToBackup -or -not $hadPlayerDirectory) -and (Test-Path -LiteralPath $PLAYER_DIR)) {
        Remove-Item -LiteralPath $PLAYER_DIR -Recurse -Force
    }
    if ($playerMovedToBackup -and (Test-Path -LiteralPath $syncBackup -PathType Container)) {
        Move-Item -LiteralPath $syncBackup -Destination $PLAYER_DIR
    }
    throw
}
if (Test-Path -LiteralPath $syncBackup -PathType Container) {
    try {
        Remove-Item -LiteralPath $syncBackup -Recurse -Force
    } catch {
        Write-Warning "The new portable payload is installed, but the old backup remains at $syncBackup."
    }
}
Write-Host "  Synchronized: $PLAYER_DIR"

# Cleanup staging
Remove-Item $STAGE_DIR -Recurse -Force
Remove-Item $CANDIDATE_DIR -Recurse -Force

Write-Host ""
Write-Host "Done: $ZIP_PATH"
