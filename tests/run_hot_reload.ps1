param(
    [string]$Compiler = (Join-Path (Split-Path -Parent $PSScriptRoot) "x64\Debug\tess.exe"),
    [ValidateRange(1, 300)]
    [int]$TimeoutSeconds = 30,
    [ValidateRange(0, 1000)]
    [int]$StressIterations = 0
)

$ErrorActionPreference = "Stop"
$compilerPath = (Resolve-Path -LiteralPath $Compiler).ProviderPath
$fixture = Join-Path $PSScriptRoot "hot_reload"
$utf8 = New-Object System.Text.UTF8Encoding($false)
$tempParent = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$testRoot = [IO.Path]::GetFullPath((Join-Path $tempParent ("tess hot reload " + [Guid]::NewGuid().ToString("N"))))
if ([IO.Path]::GetDirectoryName($testRoot) -ne (Split-Path -Parent (Join-Path $tempParent "test"))) {
    throw "Test directory escaped the temporary root: $testRoot"
}

function Start-Tessera([string[]]$Arguments, [string]$Directory) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $compilerPath
    $info.WorkingDirectory = $Directory
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.Arguments = ($Arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $info.EnvironmentVariables['TEMP'] = $testRoot
    $info.EnvironmentVariables['TMP'] = $testRoot

    $process = [Diagnostics.Process]::Start($info)
    $process.StandardInput.NewLine = "`n"
    return @{
        Process = $process
        Output = $process.StandardOutput.ReadToEndAsync()
        NextError = $process.StandardError.ReadLineAsync()
        Errors = New-Object 'System.Collections.Generic.List[string]'
        Records = Join-Path $Directory "output records.txt"
    }
}

function Read-Diagnostics($Run) {
    while ($null -ne $Run.NextError -and $Run.NextError.IsCompleted) {
        $line = $Run.NextError.GetAwaiter().GetResult()
        if ($null -eq $line) {
            $Run.NextError = $null
            break
        }
        $Run.Errors.Add($line)
        $Run.NextError = $Run.Process.StandardError.ReadLineAsync()
    }
}

function Read-Records($Run) {
    if (-not [IO.File]::Exists($Run.Records)) { return }
    $stream = [IO.File]::Open($Run.Records, 'Open', 'Read', 'ReadWrite')
    try {
        $reader = New-Object IO.StreamReader($stream)
        try {
            $lines = $reader.ReadToEnd().Split("`n")
            for ($index = 0; $index -lt $lines.Length - 1; $index++) {
                $lines[$index].TrimEnd("`r")
            }
        }
        finally { $reader.Dispose() }
    }
    finally { $stream.Dispose() }
}

function Wait-Until($Run, [scriptblock]$Condition, [string]$Description, [int]$WaitMilliseconds) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        Read-Diagnostics $Run
        if (& $Condition) { return }
        if ($Run.Process.HasExited) {
            throw "Tessera exited with $($Run.Process.ExitCode) while waiting for $Description."
        }
        Start-Sleep -Milliseconds 20
    } while ($timer.ElapsedMilliseconds -lt $WaitMilliseconds)
    throw "Timed out waiting for $Description."
}

function Invoke-Tick($Run, [int]$WaitMilliseconds) {
    $previous = @(Read-Records $Run)
    $Run.Process.StandardInput.WriteLine("tick")
    Wait-Until $Run { @(Read-Records $Run).Count -gt $previous.Count } "the next tick" $WaitMilliseconds
    $records = @(Read-Records $Run)
    if ($records.Count -ne $previous.Count + 1 -or $records[-1] -notmatch '^count=(-?\d+):(\d+)$') {
        throw "Unexpected tick records: $($records -join ', ')"
    }
    $count = [int]$Matches[1]
    if ([int]$Matches[2] -ne $Run.Process.Id) { throw "Tick ran in a different process: $($records[-1])" }
    $priorCount = 0
    if ($previous[-1] -match '^count=(-?\d+):\d+$') { $priorCount = [int]$Matches[1] }
    return ($count - $priorCount)
}

function Assert-Delta($Run, [int]$Expected, [string]$Description) {
    $actual = Invoke-Tick $Run ($TimeoutSeconds * 1000)
    if ($actual -ne $Expected) { throw "$Description expected tick delta $Expected, got $actual." }
}

function Get-HotLibraries($Run) {
    $Run.Process.Refresh()
    $Run.Process.Modules | Where-Object {
        $_.ModuleName -eq 'entry.dll' -and $_.FileName -match '\\tess-hot-[^\\]+\\generation-\d+\\'
    } | ForEach-Object { $_.FileName }
}

function Assert-Reload($Run, [int]$Cursor, [string]$Diagnostic, [int]$Before, [int]$After, [string]$Description) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $observedNewCode = $false
    do {
        $delta = Invoke-Tick $Run ([Math]::Max(1, $TimeoutSeconds * 1000 - $timer.ElapsedMilliseconds))
        if ($delta -eq $After) { $observedNewCode = $true }
        elseif ($delta -ne $Before -or $observedNewCode) {
            throw "$Description observed an unexpected or reverted tick delta of $delta."
        }
        Read-Diagnostics $Run
        $newDiagnostics = @($Run.Errors | Select-Object -Skip $Cursor)
        if (@($newDiagnostics -match [Regex]::Escape($Diagnostic)).Count -gt 0 -and $observedNewCode) {
            Assert-Delta $Run $After $Description
            Write-Host "PASS $Description"
            return
        }
        Start-Sleep -Milliseconds 25
    } while ($timer.Elapsed.TotalSeconds -lt $TimeoutSeconds)
    throw "Timed out waiting for '$Diagnostic' and tick delta $After after $Description."
}

function Stop-Tessera($Run) {
    if (-not $Run.Process.HasExited) {
        $Run.Process.StandardInput.Close()
        if (-not $Run.Process.WaitForExit(3000)) {
            $Run.Process.Kill()
            $Run.Process.WaitForExit()
        }
    }
    Read-Diagnostics $Run
    $Run.Process.Dispose()
}

function Assert-InvalidOptions([string[]]$Options, [string]$Directory, [string]$Description) {
    $run = Start-Tessera ($Options + @('app.t', '--', 'output records.txt', 'bad-cli')) $Directory
    try {
        $run.Process.StandardInput.Close()
        if (-not $run.Process.WaitForExit($TimeoutSeconds * 1000)) { throw "Timed out testing $Description." }
        Read-Diagnostics $run
        if ($run.Process.ExitCode -eq 0 -or @(Read-Records $run).Count -ne 0 -or $run.Errors.Count -eq 0) {
            throw "Expected $Description to report an error before main. Exit code $($run.Process.ExitCode). $($run.Errors -join ' ')"
        }
        Write-Host "PASS $Description"
    }
    finally { Stop-Tessera $run }
}

Write-Host "Tessera compiler $compilerPath"
try {
    $root = New-Item -ItemType Directory -Path $testRoot
    foreach ($file in @('app.t', 'delta.csec', 'thread.t')) {
        Copy-Item -LiteralPath (Join-Path $fixture $file) -Destination $root.FullName
    }
    $app = Join-Path $testRoot 'app.t'
    $helper = Join-Path $testRoot 'delta.csec'
    $alternateHelper = Join-Path $testRoot 'delta.t'
    $source = [IO.File]::ReadAllText($app)

    Assert-InvalidOptions @('--run', '--hot-entry=tick') $testRoot 'hot entry without hot reload'
    Assert-InvalidOptions @('--run', '--hot-reload') $testRoot 'hot reload without entry'
    Assert-InvalidOptions @('--run', '--hot-reload', '--hot-entry=absent') $testRoot 'missing entry function'

    $libraryRoot = Join-Path (Split-Path -Parent $PSScriptRoot) 'lib'
    $wrongThread = Start-Tessera @('--run', '--hot-reload', '--hot-entry=tick', '--lib-path', $libraryRoot, 'thread.t') $testRoot
    try {
        if (-not $wrongThread.Process.WaitForExit($TimeoutSeconds * 1000)) {
            throw 'Timed out waiting for the non-owner thread diagnostic.'
        }
        $wrongThread.Process.WaitForExit()
        Read-Diagnostics $wrongThread
        if ($wrongThread.Process.ExitCode -eq 0 -or
            -not ($wrongThread.Errors -match 'hot reload: entry called outside the execution thread')) {
            throw "Expected the hot entry to reject a non-owner thread. $($wrongThread.Errors -join ' ')"
        }
        Write-Host 'PASS a non-owner thread is rejected before the hot entry runs'
    }
    finally { Stop-Tessera $wrongThread }

    $runtimeDirectory = New-Item -ItemType Directory -Path (Join-Path $testRoot 'runtime')
    $records = Join-Path $testRoot 'output records.txt'
    $run = Start-Tessera @('--run', '--hot-reload', '--hot-entry=tick', 'app.t', '--', $records,
        'first session', $runtimeDirectory.FullName) $testRoot
    try {
        Wait-Until $run { @(Read-Records $run).Count -gt 0 } 'main initialization' ($TimeoutSeconds * 1000)
        if (@(Read-Records $run)[0] -ne "start=first session:$($run.Process.Id)") {
            throw 'main received incorrect program arguments or ran in a different process.'
        }
        Assert-Delta $run 1 'initial tick'
        Assert-Delta $run 1 'initial state continuity'

        $deltaOne = 'def tick(count: Int): Int = advance(seed(count))'
        $deltaTen = "$deltaOne + 9"
        $updated = $source.Replace($deltaOne, $deltaTen)
        $cursor = $run.Errors.Count
        $pendingApp = Join-Path $testRoot 'save.tmp'
        [IO.File]::WriteAllText($pendingApp, $updated, $utf8)
        [IO.File]::Replace($pendingApp, $app, [NullString]::Value)
        Assert-Reload $run $cursor 'hot reload: applied generation' 1 10 'atomic save of the hot entry'

        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($helper, "def advance(count: Int): Int = count + 2`n", $utf8)
        Assert-Reload $run $cursor 'hot reload: applied generation' 10 11 'save of an imported helper'

        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($app, $updated.Replace($deltaTen, 'def tick('), $utf8)
        Assert-Reload $run $cursor 'hot reload: rejected generation' 11 11 'syntax error keeps the last good code'

        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($app, $updated.Replace($deltaTen, 'def tick(count: Int): Int = "invalid"'), $utf8)
        Assert-Reload $run $cursor 'hot reload: rejected generation' 11 11 'type error keeps the last good code'

        $cursor = $run.Errors.Count
        $largeStack = New-Object Text.StringBuilder
        [void]$largeStack.AppendLine('def tick(count: Int): Int {')
        for ($index = 0; $index -lt 1400; $index++) {
            [void]$largeStack.AppendLine("var slot${index}: Int = count + $index;")
        }
        [void]$largeStack.AppendLine('var sum: Int = 0;')
        for ($index = 0; $index -lt 1400; $index++) {
            [void]$largeStack.AppendLine("sum = sum + slot$index;")
        }
        [void]$largeStack.AppendLine('return sum; }')
        [IO.File]::WriteAllText($app, $updated.Replace($deltaTen, $largeStack.ToString()), $utf8)
        Assert-Reload $run $cursor 'hot reload: DLL link failed' 11 11 'link failure keeps the last good code'

        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($app, $updated.Replace($deltaTen, 'def tick(count: Int): Int = count + csec_os_process_id()'), $utf8)
        Assert-Reload $run $cursor 'hot reload: rejected generation' 11 11 'external calls in the hot entry are rejected'

        $cursor = $run.Errors.Count
        $current = $source.Replace($deltaOne, "$deltaOne + 10")
        [IO.File]::WriteAllText($app, $current, $utf8)
        Assert-Reload $run $cursor 'hot reload: applied generation' 11 12 'valid save recovers after errors'

        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($app, $source.Replace($deltaOne, 'def tick(count: Int, step: Int = 200): Int = count + step'), $utf8)
        Assert-Reload $run $cursor 'hot reload: restart required' 12 12 'entry signature change requires restart'

        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($app, $current.Replace('var count: Int = seed(0);', 'var count: Int = seed(999);'), $utf8)
        Assert-Reload $run $cursor 'hot reload: restart required' 12 12 'main change requires restart'

        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($app, $current.Replace('def seed(count: Int): Int = count', 'def seed(count: Int): Int = count + 999'), $utf8)
        Assert-Reload $run $cursor 'hot reload: restart required' 12 12 'a helper shared with main requires restart'

        $cursor = $run.Errors.Count
        $current = $source.Replace($deltaOne, "$deltaOne + 11")
        [IO.File]::WriteAllText($app, $current, $utf8)
        Assert-Reload $run $cursor 'hot reload: applied generation' 12 13 'compatible save after restart diagnostics'

        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($alternateHelper, "def advance(count: Int): Int = count + 800`n", $utf8)
        Assert-Reload $run $cursor 'hot reload: restart required' 13 13 'a higher-priority import requires restart'

        $cursor = $run.Errors.Count
        [IO.File]::Delete($alternateHelper)
        [IO.File]::Delete($helper)
        Assert-Reload $run $cursor 'hot reload: rejected generation' 13 13 'deleted import keeps the last good code'

        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($helper, "def advance(count: Int): Int = count + 3`n", $utf8)
        Assert-Reload $run $cursor 'hot reload: applied generation' 13 14 'restoring an import recovers the session'

        $libraries = @(Get-HotLibraries $run)
        if ($libraries.Count -ne 1) { throw 'Expected one active DLL after a successful tick.' }
        $sessionDirectory = Split-Path -Parent (Split-Path -Parent $libraries[0])
        $cursor = $run.Errors.Count
        [IO.File]::WriteAllText($app, $source.Replace($deltaOne, "$deltaOne + 98"), $utf8)
        Wait-Until $run { @(Get-HotLibraries $run).Count -eq 2 } 'the preloaded candidate DLL' ($TimeoutSeconds * 1000)
        [IO.File]::WriteAllText($app, $source.Replace($deltaOne, "$deltaOne + 13"), $utf8)
        $delta = Invoke-Tick $run ($TimeoutSeconds * 1000)
        if ($delta -ne 14 -and $delta -ne 16) { throw "A stale DLL ran after a newer save, delta $delta." }
        Assert-Reload $run $cursor 'hot reload: applied generation' 14 16 'a newer save invalidates a preloaded candidate'
        if (@(Get-HotLibraries $run).Count -ne 1) { throw 'A retired or stale DLL stayed loaded.' }

        $before = 16
        for ($index = 1; $index -le $StressIterations; $index++) {
            $increment = 13 + $index
            $cursor = $run.Errors.Count
            [IO.File]::WriteAllText($app, $source.Replace($deltaOne, "$deltaOne + $increment"), $utf8)
            Assert-Reload $run $cursor 'hot reload: applied generation' $before ($before + 1) "stress generation $index"
            if (@(Get-HotLibraries $run).Count -ne 1) { throw "A DLL stayed loaded after stress generation $index." }
            $before++
        }

        if (@(Read-Records $run | Where-Object { $_ -like 'start=*' }).Count -ne 1) { throw 'main initialized more than once.' }
        $run.Process.StandardInput.WriteLine('quit')
        if (-not $run.Process.WaitForExit($TimeoutSeconds * 1000) -or $run.Process.ExitCode -ne 23) {
            throw 'The session did not propagate the exit code from main.'
        }
        if ([IO.Directory]::Exists($sessionDirectory)) { throw 'The session directory stayed behind after shutdown.' }
        Write-Host 'PASS one process and one initialization across all edits, then normal shutdown'
    }
    catch {
        Read-Diagnostics $run
        Write-Host ($run.Errors | Select-Object -Last 20 | Out-String)
        if ($run.Output.Status -eq [Threading.Tasks.TaskStatus]::RanToCompletion) {
            Write-Host ($run.Output.GetAwaiter().GetResult())
        }
        throw
    }
    finally { Stop-Tessera $run }
}
finally {
    if ([IO.Directory]::Exists($testRoot)) { Remove-Item -LiteralPath $testRoot -Recurse -Force }
}
