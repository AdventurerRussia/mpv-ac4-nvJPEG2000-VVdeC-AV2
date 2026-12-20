param(
    [ValidateSet('Fetch', 'Index', 'Search', 'ConvertPdf')]
    [string]$Task = 'Index',
    [string]$SetName = 'nvjpeg2k',
    [string]$InputPath = '',
    [string]$OutputPath = '',
    [string]$Query = '',
    [string]$Document = '',
    [ValidateSet('markdown', 'text', 'json')]
    [string]$Format = 'markdown',
    [ValidateRange(1, 100)]
    [int]$Limit = 8,
    [ValidateRange(80, 4000)]
    [int]$Context = 360,
    [ValidateRange(500, 30000)]
    [int]$ChunkChars = 6000,
    [ValidateRange(1, 200)]
    [int]$MaxPages = 40,
    [switch]$Tables,
    [switch]$Force,
    [switch]$Crawl,
    [switch]$Json
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'env.ps1')

$tool = Join-Path $PSScriptRoot 'doc_tool.py'
$defaultDocRoots = @{
    nvjpeg2k = Join-Path $projectRoot 'docs\vendor\nvidia_nvjpeg2k_v0.12'
    nvjpeg2k_hidden_081 = Join-Path $projectRoot 'docs\vendor\nvidia_nvjpeg2k_hidden_v0.8.1'
    nvjpeg2k_archive_020 = Join-Path $projectRoot 'docs\vendor\nvidia_nvjpeg2k_cuda1122_v0.2.0'
}
$defaultDocs = $defaultDocRoots[$SetName]
if (-not $defaultDocs) {
    throw "Unknown documentation set '$SetName'."
}

function Get-PythonCandidates {
    $candidates = [Collections.Generic.List[string]]::new()

    if ($env:MPV_AC4_PYTHON) {
        [void]$candidates.Add($env:MPV_AC4_PYTHON)
    }

    # The bundled workspace runtime carries pypdf/pdfplumber/lxml.  Its
    # versioned WindowsApps directory changes between Codex releases, so find
    # it instead of baking one runtime version into the project.
    $runtimeRoots = @(Get-ChildItem -LiteralPath 'C:\Program Files\WindowsApps' -Directory -Filter 'OpenAI.CodexPrimaryRuntime.*' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending)
    foreach ($root in $runtimeRoots) {
        $candidate = Join-Path $root.FullName 'dependencies\python\python.exe'
        if (Test-Path -LiteralPath $candidate) {
            [void]$candidates.Add($candidate)
        }
    }

    $candidates.Add((Join-Path $env:MPV_AC4_MSYS_ROOT 'ucrt64\bin\python.exe'))
    $systemPython = Get-Command python.exe -ErrorAction SilentlyContinue
    if ($systemPython) { [void]$candidates.Add($systemPython.Source) }

    return @($candidates | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -Unique)
}

function Select-Python {
    param([switch]$NeedsPdf)

    $probe = if ($NeedsPdf) {
        'import pypdf'
    } else {
        'import sys'
    }

    foreach ($candidate in Get-PythonCandidates) {
        try {
            & $candidate -c $probe *> $null
            if ($LASTEXITCODE -eq 0) {
                return $candidate
            }
        } catch {
            continue
        }
    }

    if ($NeedsPdf) {
        throw 'Could not find Python with pypdf. The bundled Codex Python runtime was not detected.'
    }
    throw 'Could not find a runnable Python interpreter.'
}

function Add-Argument {
    param(
        [Collections.Generic.List[string]]$List,
        [string]$Name,
        [string]$Value
    )
    if ($Value) {
        [void]$List.Add($Name)
        [void]$List.Add($Value)
    }
}

$arguments = [Collections.Generic.List[string]]::new()
$needsPdf = $Task -eq 'ConvertPdf'

switch ($Task) {
    'Fetch' {
        $python = Select-Python
        [void]$arguments.Add('fetch')
        [void]$arguments.Add('--set')
        [void]$arguments.Add($SetName)
        [void]$arguments.Add('--output')
        [void]$arguments.Add($(if ($InputPath) { $InputPath } else { $defaultDocs }))
        if ($Force) { [void]$arguments.Add('--force') }
        if ($Crawl) { [void]$arguments.Add('--crawl') }
        [void]$arguments.Add('--max-pages')
        [void]$arguments.Add([string]$MaxPages)
    }
    'Index' {
        $python = Select-Python
        [void]$arguments.Add('index')
        [void]$arguments.Add('--input')
        [void]$arguments.Add($(if ($InputPath) { $InputPath } else { $defaultDocs }))
        [void]$arguments.Add('--chunk-chars')
        [void]$arguments.Add([string]$ChunkChars)
    }
    'Search' {
        if (-not $Query) { throw 'Search requires -Query.' }
        $python = Select-Python
        [void]$arguments.Add('search')
        [void]$arguments.Add('--input')
        [void]$arguments.Add($(if ($InputPath) { $InputPath } else { $defaultDocs }))
        [void]$arguments.Add('--query')
        [void]$arguments.Add($Query)
        Add-Argument $arguments '--document' $Document
        [void]$arguments.Add('--limit')
        [void]$arguments.Add([string]$Limit)
        [void]$arguments.Add('--context')
        [void]$arguments.Add([string]$Context)
        if ($Json) { [void]$arguments.Add('--json') }
    }
    'ConvertPdf' {
        if (-not $InputPath) { throw 'ConvertPdf requires -InputPath.' }
        $python = Select-Python -NeedsPdf:$needsPdf
        [void]$arguments.Add('convert-pdf')
        [void]$arguments.Add('--input')
        [void]$arguments.Add($InputPath)
        Add-Argument $arguments '--output' $OutputPath
        [void]$arguments.Add('--format')
        [void]$arguments.Add($Format)
        if ($Tables) { [void]$arguments.Add('--tables') }
    }
}

Write-Host ("=== Documentation tool: {0} ===" -f $Task) -ForegroundColor Cyan
Write-Host ("Python: {0}" -f $python) -ForegroundColor DarkGray
& $python $tool @arguments
$exitCode = $LASTEXITCODE
if ($exitCode -ne 0) {
    throw "Documentation tool failed with exit code $exitCode."
}
