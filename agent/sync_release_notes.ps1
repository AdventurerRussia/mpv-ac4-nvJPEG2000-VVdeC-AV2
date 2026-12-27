param(
    [string]$ProjectRoot = '',
    [string]$MirrorRoot = '',
    [string]$Repo = 'AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2',
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$MinimumVersion = '3.2.3',
    [string]$OnlyVersion = '',
    [switch]$PushGitHub
)

$ErrorActionPreference = 'Stop'
if (-not $ProjectRoot) { $ProjectRoot = Split-Path -Parent $PSScriptRoot }
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot).Path
if (-not $MirrorRoot) { $MirrorRoot = Join-Path $ProjectRoot 'mpv-ac4-repo' }

if ($OnlyVersion -and $OnlyVersion -notmatch '^\d+\.\d+\.\d+$') {
    throw "Invalid release version '$OnlyVersion'; expected MAJOR.MINOR.PATCH."
}
$minimumVersionObject = [version]$MinimumVersion

function Normalize-ReleaseMarkdown {
    param([string]$Text)

    $lines = $Text -replace "`r`n", "`n" -replace "`r", "`n" -split "`n"
    $result = [Collections.Generic.List[string]]::new()
    $pending = $null
    $inFence = $false

    function Flush-Pending {
        param([ref]$Pending)
        if ($null -ne $Pending.Value) {
            $result.Add($Pending.Value)
            $Pending.Value = $null
        }
    }

    foreach ($line in $lines) {
        $trimmed = $line.Trim()
        if ($trimmed -eq '') {
            Flush-Pending ([ref]$pending)
            $result.Add('')
            continue
        }
        if ($trimmed.StartsWith('```')) {
            Flush-Pending ([ref]$pending)
            $result.Add($line)
            $inFence = -not $inFence
            continue
        }
        if ($inFence) {
            Flush-Pending ([ref]$pending)
            $result.Add($line)
            continue
        }
        if ($trimmed.StartsWith('- ')) {
            Flush-Pending ([ref]$pending)
            $pending = $trimmed
            continue
        }
        $structural = $trimmed.StartsWith('#') -or
            $trimmed.StartsWith('|') -or
            $trimmed.StartsWith('>') -or
            ($trimmed -match '^(---|\*\*\*)$')
        if ($structural) {
            Flush-Pending ([ref]$pending)
            $result.Add($line)
            continue
        }
        if ($null -ne $pending) {
            $pending = $pending + ' ' + $trimmed
        } else {
            $pending = $trimmed
        }
    }
    Flush-Pending ([ref]$pending)
    while ($result.Count -gt 0 -and $result[$result.Count - 1] -eq '') {
        $result.RemoveAt($result.Count - 1)
    }
    return (($result -join "`n") + "`n")
}

function Normalize-Eol {
    param([string]$Text)
    return ($Text -replace "`r`n", "`n" -replace "`r", "`n").TrimEnd([char]13, [char]10)
}

$notesRoot = Join-Path $ProjectRoot 'docs\releases'
if (-not (Test-Path -LiteralPath $notesRoot -PathType Container)) {
    throw "Release notes directory is missing: $notesRoot"
}
$mirrorNotesRoot = Join-Path $MirrorRoot 'docs\releases'
New-Item -ItemType Directory -Path $mirrorNotesRoot -Force | Out-Null
$noteFiles = @(Get-ChildItem -LiteralPath $notesRoot -Filter 'release_notes_*.md' -File |
    Where-Object {
        if ($_.Name -notmatch '^release_notes_(\d+\.\d+\.\d+)\.md$') { return $false }
        return ([version]$Matches[1] -ge $minimumVersionObject)
    } |
    Sort-Object Name)
if (-not $noteFiles.Count) {
    throw "No versioned release notes found in $notesRoot"
}

$versions = [Collections.Generic.List[object]]::new()
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
foreach ($file in $noteFiles) {
    $version = [regex]::Match($file.Name, '^release_notes_(\d+\.\d+\.\d+)\.md$').Groups[1].Value
    $sourceText = [IO.File]::ReadAllText($file.FullName, [Text.Encoding]::UTF8)
    $normalizedText = Normalize-ReleaseMarkdown $sourceText
    if ($sourceText -cne $normalizedText) {
        [IO.File]::WriteAllText($file.FullName, $normalizedText, $utf8NoBom)
        Write-Host ("  normalized docs/releases/release_notes_{0}.md" -f $version)
    }
    $mirrorPath = Join-Path $mirrorNotesRoot $file.Name
    $mirrorText = if (Test-Path -LiteralPath $mirrorPath -PathType Leaf) {
        [IO.File]::ReadAllText($mirrorPath, [Text.Encoding]::UTF8)
    } else { '' }
    if ((Normalize-Eol $mirrorText) -cne (Normalize-Eol $normalizedText)) {
        [IO.File]::WriteAllText($mirrorPath, $normalizedText, $utf8NoBom)
        Write-Host ("  synchronized mirror docs/releases/release_notes_{0}.md" -f $version)
    }
    $versions.Add([pscustomobject]@{ Version = $version; Path = $file.FullName; Body = $normalizedText })
}

if (-not $PushGitHub) {
    Write-Host ("Release note synchronization complete: {0} versioned file(s)." -f $versions.Count) -ForegroundColor Green
    return
}

$credentialInput = "protocol=https`nhost=github.com`n"
$credentialResult = $credentialInput | git credential fill 2>&1
$passwordLine = $credentialResult | Where-Object { $_ -match '^password=(.+)$' } | Select-Object -First 1
$token = if ($passwordLine) { ($passwordLine -replace '^password=', '') } else { '' }
if (-not $token) { throw 'GitHub token was not available through Git Credential Manager.' }
$headers = @{
    Authorization = "Bearer $token"
    Accept = 'application/vnd.github+json'
}
$apiRoot = "https://api.github.com/repos/$Repo"
$updated = 0
$unchanged = 0
$missing = 0
foreach ($entry in $versions) {
    if ($OnlyVersion -and $entry.Version -ne $OnlyVersion) { continue }
    $release = $null
    try {
        $release = Invoke-RestMethod -Uri "$apiRoot/releases/tags/v$($entry.Version)" -Method Get -Headers $headers
    } catch {
        $statusCode = if ($_.Exception.Response) { [int]$_.Exception.Response.StatusCode } else { $null }
        if ($statusCode -eq 404) {
            $missing++
            Write-Host ("  GitHub release v{0} is not published yet; local notes are ready." -f $entry.Version) -ForegroundColor DarkGray
            continue
        }
        throw
    }
    $expected = Normalize-Eol $entry.Body
    $actual = Normalize-Eol ([string]$release.body)
    if ($actual -ceq $expected) {
        $unchanged++
        continue
    }
    $payload = @{ body = $entry.Body } | ConvertTo-Json -Depth 4
    $updatedRelease = Invoke-RestMethod -Uri "$apiRoot/releases/$($release.id)" -Method Patch `
        -Headers $headers -Body ([Text.Encoding]::UTF8.GetBytes($payload)) `
        -ContentType 'application/json; charset=utf-8'
    if ((Normalize-Eol ([string]$updatedRelease.body)) -cne $expected) {
        throw "GitHub release body verification failed for v$($entry.Version)."
    }
    $updated++
    Write-Host ("  updated GitHub release v{0}: {1}" -f $entry.Version, $updatedRelease.html_url) -ForegroundColor Green
}
Write-Host ("GitHub release note synchronization complete: {0} updated, {1} unchanged, {2} not published." -f $updated, $unchanged, $missing) -ForegroundColor Green
