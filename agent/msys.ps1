param(
    [Parameter(Position=0, Mandatory=$true, ValueFromRemainingArguments=$true)]
    [string[]]$Command
)

$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'env.ps1')

$env:MSYSTEM = "UCRT64"
$env:CHERE_INVOKING = "1"
# Keep the compiler's UCRT64 runtime and MSYS helper DLLs visible to Windows
# child processes such as cc1.exe. Without this, gcc starts but cc1 fails with
# a misleading missing libgmp/libmpfr dialog.
$msysRoot = $env:MPV_AC4_MSYS_ROOT
$ucrtBin = Join-Path $msysRoot 'ucrt64\bin'
$usrBin = Join-Path $msysRoot 'usr\bin'
$env:PATH = "$ucrtBin;$usrBin;" + $env:PATH

$cmdStr = $Command -join " "

# Windows does not resolve the UCRT/GCC DLL dependencies of cc1.exe from the
# MSYS2 PATH in this installation.  Stage only the compiler runtime DLLs next
# to cc1.exe for the duration of the command; this keeps the source tree and
# the portable player distribution unchanged.
$gccRoot = Join-Path $msysRoot 'ucrt64\lib\gcc\x86_64-w64-mingw32'
$cc1Dir = Get-ChildItem -LiteralPath $gccRoot -Directory -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending |
    Select-Object -First 1 -ExpandProperty FullName
$targetBin = Join-Path $msysRoot 'ucrt64\x86_64-w64-mingw32\bin'
$downlevelDir = Join-Path $env:WINDIR "System32\downlevel"
$runtimeNames = @(
    "libgcc_s_seh-1.dll", "libgmp-10.dll", "libisl-23.dll", "libmpc-3.dll",
    "libmpfr-6.dll", "libwinpthread-1.dll", "zlib1.dll", "libzstd.dll",
    "libintl-8.dll", "libiconv-2.dll"
)
$runtimeNames += (Get-ChildItem -LiteralPath $downlevelDir -Filter "api-ms-win-crt*.dll" -ErrorAction SilentlyContinue).Name
$stagedRuntime = @()
$exitCode = 1

# A DLL staged by one wrapper must remain present until every command that
# uses it has exited. Serialise separate wrappers for their whole lifetime.
# A foreground nested wrapper inherits the owning process id and uses the
# already-staged files; it must not wait on its ancestor's mutex or remove
# the ancestor's files. Detached children must not outlive their wrapper.
$runtimeMutex = $null
$runtimeMutexHeld = $false
$stageOwnerId = 0
$nested = [int]::TryParse($env:MPV_AC4_MSYS_STAGE_OWNER, [ref]$stageOwnerId) -and
    $stageOwnerId -gt 0 -and $null -ne (Get-Process -Id $stageOwnerId -ErrorAction SilentlyContinue)
try {
    if (-not $nested) {
        $runtimeMutex = [Threading.Mutex]::new($false, 'Global\mpv-ac4-msys-runtime-stage')
        try {
            $runtimeMutexHeld = $runtimeMutex.WaitOne()
        } catch [Threading.AbandonedMutexException] {
            # The previous owner died; Windows grants this process the mutex.
            $runtimeMutexHeld = $true
        }
        if (-not $runtimeMutexHeld) { throw 'Could not acquire the MSYS runtime staging lock' }
        $env:MPV_AC4_MSYS_STAGE_OWNER = [string]$PID
    }
    $toolDirectories = @($cc1Dir, $targetBin) |
        Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Container) }
    if (-not $nested -and $cc1Dir -and (Test-Path -LiteralPath (Join-Path $cc1Dir "cc1.exe") -PathType Leaf)) {
        foreach ($runtimeName in $runtimeNames) {
            $runtimeSource = if ($runtimeName -like "api-ms-win-crt*") {
                Join-Path $downlevelDir $runtimeName
            } else {
                Join-Path $ucrtBin $runtimeName
            }
            foreach ($toolDirectory in $toolDirectories) {
                $runtimeTarget = Join-Path $toolDirectory $runtimeName
                if ((Test-Path -LiteralPath $runtimeSource) -and -not (Test-Path -LiteralPath $runtimeTarget)) {
                    Copy-Item -LiteralPath $runtimeSource -Destination $runtimeTarget
                    $stagedRuntime += $runtimeTarget
                }
            }
        }
    }

    $bash = Join-Path $msysRoot 'usr\bin\bash.exe'
    if (-not (Test-Path -LiteralPath $bash -PathType Leaf)) {
        throw "MSYS2 bash was not found: $bash"
    }
    & $bash --login -c "$cmdStr"
    $exitCode = $LASTEXITCODE
} finally {
    foreach ($runtimeTarget in $stagedRuntime) {
        Remove-Item -LiteralPath $runtimeTarget -Force -ErrorAction SilentlyContinue
    }
    if ($runtimeMutexHeld) { $runtimeMutex.ReleaseMutex() }
    if ($runtimeMutex) { $runtimeMutex.Dispose() }
}

exit $exitCode

