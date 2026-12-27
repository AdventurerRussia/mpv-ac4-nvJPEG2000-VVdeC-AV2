param(
    [string]$Version = '',
    [string]$TagName = '',
    [string]$ZipPath = '',
    [string]$NotesPath = '',
    [string]$ReleaseTitle = '',
    [string]$Repo = 'AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2',
    [switch]$Draft,
    [switch]$Prerelease,
    [switch]$Overwrite,
    [switch]$SkipReleaseNotesSync,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$envScript = Join-Path $PSScriptRoot 'env.ps1'
if (Test-Path -LiteralPath $envScript) {
    . $envScript
}

if (-not $Version -and -not $TagName) {
    throw 'Specify -Version (for example 2.0.1) or an exact -TagName (for example v2.0.1).'
}
if ($Version -and $Version -notmatch '^\d+\.\d+\.\d+$') {
    throw "Invalid version '$Version'; expected MAJOR.MINOR.PATCH."
}
if (-not $TagName) {
    $TagName = "v$Version"
}
if (-not $Version -and $TagName -match '^v?(\d+\.\d+\.\d+)$') {
    $Version = $Matches[1]
}
if (-not $Version) {
    throw 'Release publication requires a MAJOR.MINOR.PATCH version and its exact v-prefixed tag.'
}

# Check source repositories before inspecting the mirror or any remote state.
# This also applies to direct DryRun calls and leaves all repositories intact.
& (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_release_sources.ps1') -Mode Sources
if ($LASTEXITCODE -ne 0) { throw 'GitHub publication blocked: source repositories are not clean.' }

$targetCommitish = 'main'
$sourceHead = ''
$releaseGitRoot = $null
if ($Version) {
    if ($TagName -ne "v$Version") {
        throw "Versioned releases must use tag v$Version; received '$TagName'."
    }

    $releaseGitRoot = if (Test-Path -LiteralPath (Join-Path $projectRoot '.git')) {
        $projectRoot
    } else {
        Join-Path $projectRoot 'mpv-ac4-repo'
    }
    if (-not (Test-Path -LiteralPath (Join-Path $releaseGitRoot '.git'))) {
        throw "Release mirror Git repository is unavailable: $releaseGitRoot"
    }

    $safeDirectory = "safe.directory=$releaseGitRoot"
    $branchOutput = & git '-c' $safeDirectory '-C' $releaseGitRoot 'branch' '--show-current' 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw 'Unable to read the release mirror branch.'
    }
    $releaseBranch = ($branchOutput | Select-Object -First 1).ToString().Trim()
    if ($releaseBranch -ne 'main') {
        throw "Versioned GitHub releases must be created from main; current branch is '$releaseBranch'."
    }

    $workingTree = @(& git '-c' $safeDirectory '-C' $releaseGitRoot 'status' '--porcelain' 2>&1)
    if ($LASTEXITCODE -ne 0) {
        throw 'Unable to inspect the release mirror working tree.'
    }
    if (@($workingTree | Where-Object { $_ -and $_.ToString().Trim() }).Count -gt 0) {
        throw 'The release mirror must be clean before creating a versioned GitHub release.'
    }

    $headOutput = & git '-c' $safeDirectory '-C' $releaseGitRoot 'rev-parse' 'HEAD' 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw 'Unable to resolve the release source commit.'
    }
    $targetCommitish = ($headOutput | Select-Object -First 1).ToString().Trim()
    $sourceHead = $targetCommitish
    if ($sourceHead -notmatch '^[0-9a-fA-F]{40}$') {
        throw "Git returned an invalid release commit ID: '$sourceHead'."
    }
}

# Resolve the remote tag source before validating release-note metadata. A
# requested overwrite must fail on a tag/source mismatch before any other
# release metadata can obscure the reason for refusing the operation. This
# check is deliberately skipped for DryRun so DryRun remains local-only.
if ($Version -and -not $DryRun) {
    $safeDirectory = "safe.directory=$releaseGitRoot"
    $remoteMain = @(& git '-c' $safeDirectory '-C' $releaseGitRoot 'ls-remote' 'origin' 'refs/heads/main' 2>&1)
    if ($LASTEXITCODE -ne 0) {
        throw 'Unable to verify origin/main before creating the release.'
    }
    $remoteMainHash = if ($remoteMain.Count -gt 0) { ($remoteMain[0] -split '\s+')[0] } else { '' }

    $tagRefs = @(& git '-c' $safeDirectory '-C' $releaseGitRoot 'ls-remote' '--tags' 'origin' "refs/tags/$TagName" "refs/tags/$TagName^{}" 2>&1)
    if ($LASTEXITCODE -ne 0) {
        throw "Unable to verify the remote tag $TagName."
    }
    $remoteTagObject = ''
    $remoteTagCommit = ''
    foreach ($row in $tagRefs) {
        $parts = $row.ToString() -split '\s+'
        if ($parts.Count -lt 2) { continue }
        if ($parts[1] -eq "refs/tags/$TagName^{}") {
            $remoteTagCommit = $parts[0]
            break
        }
        if ($parts[1] -eq "refs/tags/$TagName") {
            $remoteTagObject = $parts[0]
        }
    }
    if (-not $remoteTagCommit) {
        $remoteTagCommit = $remoteTagObject
    }
    if ($remoteTagCommit) {
        if ($remoteTagCommit -ne $sourceHead) {
            throw "Existing tag $TagName points to $remoteTagCommit, not current HEAD $sourceHead. Use a new version; overwriting this release would misrepresent its source."
        }
        $targetCommitish = $remoteTagCommit
    } elseif ($remoteMainHash -ne $sourceHead) {
        throw "No remote tag exists, and release source HEAD $sourceHead does not match origin/main $remoteMainHash. Push the reviewed main commit before creating the release."
    }
    if ($targetCommitish -notmatch '^[0-9a-fA-F]{40}$') {
        throw "Unable to resolve the release source commit for $TagName."
    }
}

if (-not $ZipPath -and $Version) {
    $ZipPath = "R:\release_assets\MPV-AC4-nvJPEG2000-Windows-$Version-x64.zip"
}
if (-not $NotesPath -and $Version) {
    $mirrorNotes = "R:\mpv-ac4-repo\docs\releases\release_notes_$Version.md"
    $rootNotes = "R:\docs\releases\release_notes_$Version.md"
    $NotesPath = if (Test-Path -LiteralPath $mirrorNotes) { $mirrorNotes } else { $rootNotes }
}
if (-not $ZipPath) { throw 'Unable to infer -ZipPath; specify the release archive explicitly.' }
if (-not $NotesPath) { throw 'Unable to infer -NotesPath; specify the release notes explicitly.' }
if (-not (Test-Path -LiteralPath $ZipPath)) { throw "Release archive not found: $ZipPath" }
if (-not (Test-Path -LiteralPath $NotesPath)) { throw "Release notes not found: $NotesPath" }

# These guards apply equally to DryRun, existing releases and overwrite mode.
# No credentials or external requests are made until every local check passes.
$powerShell = (Get-Command powershell.exe).Source
& $powerShell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_release_sources.ps1') -Mode Publish
if ($LASTEXITCODE -ne 0) { throw 'GitHub publication blocked: source guard failed.' }
& $powerShell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_test_registry.ps1') -ProjectRoot $projectRoot
if ($LASTEXITCODE -ne 0) { throw 'GitHub publication blocked: unregistered or undocumented test(s) found in tests/. Wire them into agent/run_all_tests.ps1 (default or explicit -Only/-Include*) and document them in GEMINI.md before publishing.' }
& $powerShell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build_provenance.ps1') -Mode Verify
if ($LASTEXITCODE -ne 0) { throw 'GitHub publication blocked: build provenance check failed.' }
& $powerShell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_release_payload.ps1') -ZipPath $ZipPath
if ($LASTEXITCODE -ne 0) { throw 'GitHub publication blocked: release payload does not match the current build.' }

$zipFile = Get-Item -LiteralPath $ZipPath
$assetName = $zipFile.Name
$assetDigest = 'sha256:' + (Get-FileHash -LiteralPath $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
if ($Version) {
    $expectedName = "MPV-AC4-nvJPEG2000-Windows-$Version-x64.zip"
    if ($zipFile.Name -ne $expectedName) {
        throw "Archive name '$($zipFile.Name)' does not match the release version. Expected '$expectedName'."
    }
}
if (-not $ReleaseTitle) {
    $ReleaseTitle = "MPV-Andromeda $TagName"
}

$bodyText = [System.IO.File]::ReadAllText($NotesPath, [System.Text.Encoding]::UTF8)
$releaseHeadingPattern = "(?m)^## v{0} \u2014 " -f [regex]::Escape($Version)
if ($Version -and $bodyText -notmatch $releaseHeadingPattern) {
    throw 'Release notes must start with the expected version heading.'
}
if ($Version -and $bodyText -match '(?i)\blibplacebo\b') {
    throw 'Release notes must not list libplacebo (permanent release-notes policy).'
}
if ($Version) {
    $requiredComponents = @('mpv', 'FFmpeg', 'nvJPEG2000', 'VVdeC', 'dav1d', 'libdav2d', 'yt-dlp')
    $missingComponents = @($requiredComponents | Where-Object { $bodyText -notmatch ('\*\*' + [regex]::Escape($_) + '\*\*') })
    if ($missingComponents.Count -gt 0) {
        throw "Release notes Component Versions section is missing: $($missingComponents -join ', ')."
    }
}
$payloadObject = @{
    tag_name         = $TagName
    name             = $ReleaseTitle
    body             = $bodyText
    draft            = [bool]$Draft
    prerelease       = [bool]$Prerelease
    target_commitish = $targetCommitish
}
$payload = $payloadObject | ConvertTo-Json -Depth 4

if (-not $DryRun -and -not $SkipReleaseNotesSync) {
    $notesSync = Join-Path $PSScriptRoot 'sync_release_notes.ps1'
    if (Test-Path -LiteralPath $notesSync) {
        & (Get-Command powershell.exe).Source -NoProfile -ExecutionPolicy Bypass -File $notesSync `
            -ProjectRoot $projectRoot -MirrorRoot (Join-Path $projectRoot 'mpv-ac4-repo') `
            -Repo $Repo -PushGitHub
        if ($LASTEXITCODE -ne 0) {
            throw 'GitHub publication blocked: release note synchronization failed.'
        }
        $postSyncTree = @(& git '-c' ("safe.directory={0}" -f $releaseGitRoot) '-C' $releaseGitRoot 'status' '--porcelain' 2>&1)
        if ($LASTEXITCODE -ne 0) {
            throw 'Unable to verify the release mirror after release note synchronization.'
        }
        if (@($postSyncTree | Where-Object { $_ -and $_.ToString().Trim() }).Count -gt 0) {
            throw 'GitHub publication blocked: release note synchronization changed the mirror. Commit and push the synchronized notes first.'
        }
        $bodyText = [System.IO.File]::ReadAllText($NotesPath, [System.Text.Encoding]::UTF8)
        $payloadObject.body = $bodyText
        $payload = $payloadObject | ConvertTo-Json -Depth 4
    }
}

Write-Host '=== GitHub release upload plan ===' -ForegroundColor Cyan
Write-Host ("Repository: {0}" -f $Repo)
Write-Host ("Tag:        {0}" -f $TagName)
Write-Host ("Title:      {0}" -f $ReleaseTitle)
Write-Host ("Notes:      {0}" -f $NotesPath)
if ($Version) {
    Write-Host ("Source:     {0} ({1})" -f $releaseBranch, $targetCommitish)
}
Write-Host ("Archive:    {0} ({1:N1} MB)" -f $ZipPath, ($zipFile.Length / 1MB))
Write-Host ("SHA-256:    {0}" -f $assetDigest)
Write-Host ("Mode:       {0}" -f $(if ($Overwrite) { 'create or update' } else { 'create only' }))

if ($DryRun) {
    Write-Host 'Dry run complete. No credentials were read and no GitHub request was sent.' -ForegroundColor Yellow
    return
}

$payloadObject.target_commitish = $targetCommitish
$payload = $payloadObject | ConvertTo-Json -Depth 4
$payloadBytes = [System.Text.Encoding]::UTF8.GetBytes($payload)
if ($Version -and -not $DryRun) {
    Write-Host ("Verified release tag source: {0} -> {1}." -f $TagName, $targetCommitish) -ForegroundColor Green
}

$credentialInput = "protocol=https`nhost=github.com`n"
$credentialResult = $credentialInput | git credential fill 2>&1
$passwordLine = $credentialResult | Where-Object { $_ -match '^password=(.+)$' } | Select-Object -First 1
$token = if ($passwordLine) { ($passwordLine -replace '^password=', '') } else { '' }
if (-not $token) {
    throw 'GitHub token was not available through Git Credential Manager.'
}

$headers = @{
    Authorization = "Bearer $token"
    Accept        = 'application/vnd.github+json'
}
$apiRoot = "https://api.github.com/repos/$Repo"
$release = $null

try {
    $release = Invoke-RestMethod -Uri "$apiRoot/releases/tags/$TagName" -Method Get -Headers $headers
} catch {
    $statusCode = $null
    if ($_.Exception.Response) {
        $statusCode = [int]$_.Exception.Response.StatusCode
    }
    if ($statusCode -ne 404) {
        throw
    }
}

$payloadBytes = [System.Text.Encoding]::UTF8.GetBytes($payload)
$expectedBody = [regex]::Replace($bodyText, '\r\n?', "`n").TrimEnd([char]13, [char]10)
if ($release) {
    if (-not $Overwrite) {
        $existingBody = [regex]::Replace([string]$release.body, '\r\n?', "`n").TrimEnd([char]13, [char]10)
        if ($release.name -ne $ReleaseTitle -or $existingBody -ne $expectedBody) {
            throw "GitHub release $TagName exists with different metadata. Re-run with -Overwrite only if replacing it is intentional."
        }
        $existingAsset = @($release.assets | Where-Object { $_.name -eq $assetName } | Select-Object -First 1)
        if ($existingAsset) {
            if ([long]$existingAsset[0].size -eq [long]$zipFile.Length -and
                [string]$existingAsset[0].digest -eq $assetDigest) {
                Write-Host "GitHub release $TagName already contains the verified asset $assetName." -ForegroundColor Green
                Write-Host ("Release: {0}" -f $release.html_url)
                Write-Host ("Asset:   {0}" -f $existingAsset[0].browser_download_url)
                return
            }
            throw "GitHub release already contains a different or unverifiable asset $assetName. Re-run with -Overwrite only if replacing it is intentional."
        }
        Write-Host "Resuming GitHub release $TagName; its archive asset is not present yet."
    } else {
        Write-Host "Updating existing release $TagName..."
        $release = Invoke-RestMethod -Uri "$apiRoot/releases/$($release.id)" -Method Patch -Headers $headers -Body $payloadBytes -ContentType 'application/json; charset=utf-8'
    }
} else {
    Write-Host "Creating GitHub release $TagName..."
    $release = Invoke-RestMethod -Uri "$apiRoot/releases" -Method Post -Headers $headers -Body $payloadBytes -ContentType 'application/json; charset=utf-8'
}

$existingAsset = @($release.assets | Where-Object { $_.name -eq $assetName } | Select-Object -First 1)
if ($Overwrite -and $existingAsset) {
    Write-Host "Removing existing asset $assetName..."
    Invoke-RestMethod -Uri "$apiRoot/releases/assets/$($existingAsset.id)" -Method Delete -Headers $headers | Out-Null
}

$uploadBase = $release.upload_url -replace '\{\?[^}]*\}', ''
$uploadUri = "${uploadBase}?name=$([uri]::EscapeDataString($assetName))"
$uploadHeaders = @{
    Authorization = "Bearer $token"
    Accept        = 'application/vnd.github+json'
    'Content-Type' = 'application/zip'
}
Write-Host "Uploading $assetName..."
$asset = Invoke-RestMethod -Uri $uploadUri -Method Post -Headers $uploadHeaders -InFile $ZipPath
if ($asset.name -ne $assetName) {
    throw "GitHub uploaded an unexpected asset name: '$($asset.name)'. Expected '$assetName'."
}
if ([long]$asset.size -ne [long]$zipFile.Length) {
    throw "GitHub asset size mismatch: local=$($zipFile.Length), remote=$($asset.size)."
}
if ([string]$asset.digest -ne $assetDigest) {
    throw "GitHub asset digest mismatch: local=$assetDigest, remote=$($asset.digest)."
}

Write-Host ''
Write-Host 'GitHub release published successfully.' -ForegroundColor Green
Write-Host ("Release: {0}" -f $release.html_url)
Write-Host ("Asset:   {0}" -f $asset.browser_download_url)
Write-Host ("SHA-256: {0}" -f $asset.digest)
