param(
    [string]$ReportPath = ''
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$envScript = Join-Path $PSScriptRoot 'env.ps1'
if (Test-Path -LiteralPath $envScript) {
    . $envScript
}

$repositories = @(
    [PSCustomObject]@{ Name = 'FFmpeg'; Path = 'R:\src\ffmpeg-upstream' },
    [PSCustomObject]@{ Name = 'mpv'; Path = 'R:\src\mpv' },
    [PSCustomObject]@{ Name = 'release mirror'; Path = (Join-Path $projectRoot 'mpv-ac4-repo') }
)

function Invoke-RepoGit {
    param(
        [string]$Repository,
        [string[]]$Arguments
    )

    $previousErrorAction = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $output = & git '-c' ("safe.directory={0}" -f $Repository) '-C' $Repository @Arguments 2>&1
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previousErrorAction
    }
    [PSCustomObject]@{
        Output = @($output)
        Code   = $code
    }
}

Write-Host '=== Git status across project repositories ===' -ForegroundColor Cyan
$report = @()

foreach ($repository in $repositories) {
    if (-not (Test-Path -LiteralPath (Join-Path $repository.Path '.git'))) {
        Write-Host ("[FAIL] {0}: repository unavailable at {1}" -f $repository.Name, $repository.Path) -ForegroundColor Red
        $report += [PSCustomObject]@{ Name = $repository.Name; Path = $repository.Path; Available = $false }
        continue
    }

    $branchResult = Invoke-RepoGit $repository.Path @('branch', '--show-current')
    $branch = if ($branchResult.Code -eq 0) { ($branchResult.Output | Select-Object -First 1).ToString().Trim() } else { '' }
    $statusResult = Invoke-RepoGit $repository.Path @('status', '--short')
    $statusLines = @($statusResult.Output | Where-Object { $_ -and $_.ToString().Trim() })
    $headResult = Invoke-RepoGit $repository.Path @('log', '-1', '--oneline')
    $head = if ($headResult.Code -eq 0) { ($headResult.Output | Select-Object -First 1).ToString().Trim() } else { '' }
    $upstreamResult = Invoke-RepoGit $repository.Path @('rev-parse', '--abbrev-ref', '--symbolic-full-name', '@{u}')
    $upstream = if ($upstreamResult.Code -eq 0) { ($upstreamResult.Output | Select-Object -First 1).ToString().Trim() } else { '' }
    $ahead = $null
    $behind = $null
    if ($upstreamResult.Code -eq 0 -and $upstream) {
        $countsResult = Invoke-RepoGit $repository.Path @('rev-list', '--left-right', '--count', ("{0}...{1}" -f $branch, $upstream))
        if ($countsResult.Code -eq 0) {
            $counts = (($countsResult.Output | Select-Object -First 1).ToString().Trim() -split '\s+')
            if ($counts.Count -ge 2) {
                $ahead = $counts[0]
                $behind = $counts[1]
            }
        }
    }

    $state = if ($statusLines.Count -eq 0) { 'clean' } else { "dirty ($($statusLines.Count) change(s))" }
    Write-Host ("`n[{0}] {1}" -f $repository.Name, $repository.Path) -ForegroundColor White
    Write-Host ("  branch: {0}; {1}" -f $branch, $state)
    Write-Host ("  HEAD:   {0}" -f $head)
    if ($upstream) {
        Write-Host ("  remote: {0}; ahead={1}, behind={2}" -f $upstream, $ahead, $behind)
    } else {
        Write-Host '  remote: no upstream configured' -ForegroundColor Yellow
    }
    if ($statusLines.Count -gt 0) {
        $statusLines | ForEach-Object { Write-Host ("    {0}" -f $_) -ForegroundColor Yellow }
    }

    $report += [PSCustomObject]@{
        Name      = $repository.Name
        Path      = $repository.Path
        Available = $true
        Branch    = $branch
        Head      = $head
        Upstream  = $upstream
        Ahead     = $ahead
        Behind    = $behind
        Changes   = $statusLines
    }
}

if ($ReportPath) {
    $reportDirectory = Split-Path -Parent $ReportPath
    if ($reportDirectory) {
        New-Item -ItemType Directory -Path $reportDirectory -Force | Out-Null
    }
    $report | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $ReportPath -Encoding UTF8
    Write-Host ("Report: {0}" -f $ReportPath)
}
