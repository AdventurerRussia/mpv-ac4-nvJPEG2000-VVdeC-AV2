function Start-HiddenTestProcess {
    param(
        [Parameter(Mandatory)][string]$FilePath,
        [Parameter(Mandatory)][string]$WorkingDirectory,
        [string[]]$Arguments = @(),
        [string]$Stdout,
        [string]$Stderr
    )

    $options = @{
        FilePath = $FilePath
        WorkingDirectory = $WorkingDirectory
        WindowStyle = 'Hidden'
        PassThru = $true
        ErrorAction = 'Stop'
    }
    if ($Arguments.Count) { $options.ArgumentList = $Arguments }
    if ($Stdout) { $options.RedirectStandardOutput = $Stdout }
    if ($Stderr) { $options.RedirectStandardError = $Stderr }
    $process = Start-Process @options
    # Retain the process handle so fast-exiting tests retain their exit code.
    $null = $process.Handle
    return $process
}

function Wait-TestExit {
    param([Diagnostics.Process]$Process, [int]$TimeoutSeconds)

    try {
        if (-not $Process.WaitForExit($TimeoutSeconds * 1000)) {
            if (-not $Process.HasExited) { $Process.Kill() }
            $Process.WaitForExit()
            throw "Process $($Process.Id) exceeded the ${TimeoutSeconds}s test deadline."
        }
        return $Process.ExitCode
    } finally {
        $Process.Dispose()
    }
}
