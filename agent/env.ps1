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

# Compare directory identities, not marker names or file contents: another
# checkout can also contain agent/env.ps1. Windows resolves SUBST drives and
# directory links when opening the directory, so both handles identify the
# actual directory even when the script itself was invoked through R:.
if (-not ('MpvAc4DirectoryIdentity' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

public static class MpvAc4DirectoryIdentity {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern SafeFileHandle CreateFileW(string path, uint access, uint share,
        IntPtr security, uint creation, uint flags, IntPtr template);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern uint GetFinalPathNameByHandleW(SafeFileHandle handle,
        StringBuilder path, uint size, uint flags);

    public static string Resolve(string path) {
        using (SafeFileHandle handle = CreateFileW(path, 0, 7, IntPtr.Zero, 3,
                                                   0x02000000, IntPtr.Zero)) {
            if (handle.IsInvalid)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot open directory " + path);
            var result = new StringBuilder(32768);
            uint length = GetFinalPathNameByHandleW(handle, result, (uint)result.Capacity, 0);
            if (length == 0 || length >= result.Capacity)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot resolve directory " + path);
            return result.ToString().TrimEnd('\\');
        }
    }
}
'@
}
$envActualRoot = [MpvAc4DirectoryIdentity]::Resolve($envDriveRoot)
$envExpectedRoot = [MpvAc4DirectoryIdentity]::Resolve($envProjectRoot)
if (-not [string]::Equals($envActualRoot, $envExpectedRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "R: is mounted to a different directory ($envActualRoot). Expected: $envExpectedRoot"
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

