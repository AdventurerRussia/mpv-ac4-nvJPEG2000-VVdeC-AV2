$ErrorActionPreference = 'Stop'

# Resolve the project from this script instead of baking the author's absolute
# path into every caller.  The physical directory contains a space, so the
# short substituted drive remains the canonical path for MSYS2 and windres.
# Use env-prefixed variable names because this file is dot-sourced and must not
# overwrite a caller's `$projectRoot` or `$tmpRoot` variable.
$envProjectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$envDriveRoot = 'R:\'

if (-not (Test-Path -LiteralPath $envDriveRoot)) {
    & subst R: $envProjectRoot
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $envDriveRoot)) {
        throw "Could not mount R: to the project root: $envProjectRoot"
    }
}

# Do not silently work in an unrelated R: drive.  A pre-existing mapping is
# accepted only when it exposes this project's marker file; otherwise the
# failure is explicit and actionable.
$envProjectMarker = Join-Path $envDriveRoot 'agent\env.ps1'
if (-not (Test-Path -LiteralPath $envProjectMarker -PathType Leaf)) {
    throw "R: is mounted, but it does not point to this project. Expected: $envProjectMarker"
}

$envTmpRoot = Join-Path $envDriveRoot 'tmp'
if (-not (Test-Path -LiteralPath $envTmpRoot -PathType Container)) {
    New-Item -ItemType Directory -Path $envTmpRoot -Force | Out-Null
}

Set-Location -LiteralPath $envDriveRoot

# Export stable locations for scripts that need to invoke tools from a child
# PowerShell process.  Callers should use these values instead of a user's
# physical path or a hard-coded compiler version.
$env:MPV_AC4_PROJECT_ROOT = $envProjectRoot
$env:MPV_AC4_DRIVE_ROOT = $envDriveRoot
$env:MPV_AC4_MSYS_ROOT = (Join-Path $envDriveRoot 'msys64')
$env:MPV_AC4_ENV_READY = '1'

$env:TEMP = $envTmpRoot
$env:TMP = $envTmpRoot
$env:XDG_CACHE_HOME = '/r/cache'
$env:PIP_CACHE_DIR = '/r/cache/pip'
$env:npm_config_cache = '/r/cache/npm'
$env:GIT_CONFIG_GLOBAL = '/r/home/.gitconfig'
$env:HOME = '/r/home'

