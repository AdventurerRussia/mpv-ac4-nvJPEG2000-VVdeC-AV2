param(
    [string]$BinaryPath = '',
    [string]$ReportPath = ''
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$envScript = Join-Path $PSScriptRoot 'env.ps1'
if (Test-Path -LiteralPath $envScript) {
    . $envScript
}

if (-not $BinaryPath) {
    $BinaryPath = 'R:\MPV PLAYER AC-4\mpv.exe'
}
if (-not (Test-Path -LiteralPath $BinaryPath)) {
    throw "Binary not found: $BinaryPath"
}

$objdump = Join-Path $projectRoot 'msys64\ucrt64\bin\objdump.exe'
if (-not (Test-Path -LiteralPath $objdump)) {
    $objdumpCommand = Get-Command 'objdump.exe' -ErrorAction SilentlyContinue
    if ($objdumpCommand) {
        $objdump = $objdumpCommand.Source
    }
}
if (-not (Test-Path -LiteralPath $objdump)) {
    throw 'objdump.exe is required to inspect PE imports but was not found.'
}

$searchDirectories = @(
    (Split-Path -Parent (Get-Item -LiteralPath $BinaryPath).FullName),
    'R:\install\bin',
    'R:\msys64\ucrt64\bin',
    (Join-Path $env:SystemRoot 'System32')
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -Unique
$systemRoot = (Join-Path $env:SystemRoot 'System32').TrimEnd('\')

# These are supplied by Windows or are API-set forwarding names, not files
# expected in the portable distribution. Third-party/runtime DLLs are never
# ignored so a missing MinGW or FFmpeg dependency remains visible.
$systemImportPattern = '^(api-ms-win-|ext-ms-win-|KERNEL32|KERNELBASE|USER32|GDI32|ADVAPI32|SHELL32|OLE32|OLEAUT32|IMM32|VERSION|WINMM|AVRT|DWMAPI|SHCORE|OPENGL32|CRYPT32|BCRYPT|IPHLPAPI|SECUR32|WLDAP32|WS2_32|SHLWAPI|XMLLITE|NTDLL|COMBASE|SETUPAPI|DXGI|D3D11|D3D12|D3D9|DWRITE|D2D1|MF|MFPLAT|MFT|MSVCP|VCRUNTIME|ucrtbase|USERENV|PSAPI|COMDLG32|OLEACC|WINHTTP|WININET|XINPUT|NVCUDA).*\.DLL$'

function Resolve-ImportedDll {
    param(
        [string]$ImportName,
        [string]$ImporterPath
    )

    $importerDirectory = Split-Path -Parent $ImporterPath
    $candidates = @((Join-Path $importerDirectory $ImportName)) + @(
        $searchDirectories | ForEach-Object { Join-Path $_ $ImportName }
    )
    foreach ($candidate in ($candidates | Select-Object -Unique)) {
        if (Test-Path -LiteralPath $candidate) {
            # fast_rebuild_nvjpeg.ps1 intentionally marks the deployed
            # avcodec DLL hidden. Get-Item without -Force can report a false
            # missing dependency even though Windows can load the file.
            return (Get-Item -LiteralPath $candidate -Force).FullName
        }
    }
    return $null
}

Write-Host '=== Runtime DLL import audit ===' -ForegroundColor Cyan
Write-Host ("Root binary: {0}" -f (Get-Item -LiteralPath $BinaryPath -Force).FullName)
Write-Host ("objdump:     {0}" -f $objdump)

$pending = [System.Collections.Generic.Queue[string]]::new()
$pending.Enqueue((Get-Item -LiteralPath $BinaryPath -Force).FullName)
$seen = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
$missing = @()

while ($pending.Count -gt 0) {
    $filePath = $pending.Dequeue()
    if (-not $seen.Add($filePath)) {
        continue
    }

    $imports = @(
        & $objdump -p $filePath 2>$null |
            Select-String 'DLL Name:\s+(.+)$' |
            ForEach-Object { $_.Matches[0].Groups[1].Value.Trim() }
    )
    foreach ($importName in ($imports | Select-Object -Unique)) {
        if ($importName -match $systemImportPattern) {
            continue
        }
        $resolved = Resolve-ImportedDll $importName $filePath
        if ($resolved) {
            # Windows system DLLs are valid resolution targets, but their own
            # API-set imports are outside the portable package's closure. Do
            # not recursively walk the entire operating system image set.
            if (-not $resolved.StartsWith($systemRoot + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
                $pending.Enqueue($resolved)
            }
        } else {
            $missing += [PSCustomObject]@{
                Importer = $filePath
                Import   = $importName
            }
        }
    }
}

if ($missing.Count -eq 0) {
    Write-Host ("PASS: scanned {0} PE file(s); all non-system imports resolved." -f $seen.Count) -ForegroundColor Green
} else {
    Write-Host ("FAIL: scanned {0} PE file(s); {1} import(s) are unresolved:" -f $seen.Count, $missing.Count) -ForegroundColor Red
    $missing | Sort-Object Import, Importer | ForEach-Object {
        Write-Host ("  {0} <- {1}" -f $_.Import, $_.Importer) -ForegroundColor Red
    }
}

if ($ReportPath) {
    $report = [PSCustomObject]@{
            Binary            = (Get-Item -LiteralPath $BinaryPath -Force).FullName
        ScannedFiles      = @($seen | Sort-Object)
        SearchDirectories = @($searchDirectories)
        MissingImports    = @($missing)
        Passed            = ($missing.Count -eq 0)
    }
    $reportDirectory = Split-Path -Parent $ReportPath
    if ($reportDirectory) {
        New-Item -ItemType Directory -Path $reportDirectory -Force | Out-Null
    }
    $report | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $ReportPath -Encoding UTF8
    Write-Host ("Report: {0}" -f $ReportPath)
}

if ($missing.Count -gt 0) {
    exit 1
}
