param(
    [string]$Filter = "*",
    [string]$Exe = "",
    [string]$Suite = "macros",
    [int]$TimeoutSeconds = 20
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $repoRoot "x64\Debug\tess.exe" }
if (-not (Test-Path $Exe)) { Write-Error "Compiler not found: $Exe" }

$work = Join-Path ([System.IO.Path]::GetTempPath()) ("tess-macros-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force $work | Out-Null

function Invoke-Tess([string[]]$Arguments) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = ($Arguments | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' '
    $psi.WorkingDirectory = $repoRoot
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi
    $null = $p.Start()
    $out = $p.StandardOutput.ReadToEndAsync()
    $err = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
        try { $p.Kill() } catch {}
        $p.WaitForExit()
        return [pscustomobject]@{ Code = 124; Out = $out.Result; Err = "timed out" }
    }
    $p.WaitForExit()
    return [pscustomobject]@{ Code = $p.ExitCode; Out = $out.Result; Err = $err.Result }
}

$results = New-Object System.Collections.Generic.List[object]
function Add-Result([string]$Group, [string]$Name, [bool]$Pass, [string]$Detail) {
    $results.Add([pscustomobject]@{ Group = $Group; Test = $Name; Pass = $Pass; Detail = $Detail })
}

$base = Join-Path $PSScriptRoot $Suite

foreach ($file in Get-ChildItem (Join-Path $base "positive") -Filter *.t -ErrorAction SilentlyContinue | Where-Object { $_.Name -like $Filter } | Sort-Object Name) {
    $ll = Join-Path $work ($file.BaseName + ".ll")
    $c = Invoke-Tess @("--emit-ir", "-o", $ll, $file.FullName)
    if ($c.Code -ne 0) { Add-Result "positive" $file.Name $false ("compile exit $($c.Code): " + ($c.Err + $c.Out).Trim()); continue }
    $bytes = [System.IO.File]::ReadAllBytes($ll)
    if ($bytes -contains 1) { Add-Result "positive" $file.Name $false "hygiene marker byte leaked into IR"; continue }
    $run = @("--run-ir", $ll)
    if ($file.BaseName -like "serde*") { $run += @("--", (Join-Path $work ($file.BaseName + ".bin"))) }
    $r = Invoke-Tess $run
    Add-Result "positive" $file.Name ($r.Code -eq 0) ("run exit $($r.Code)")
}

foreach ($file in Get-ChildItem (Join-Path $base "negative") -Filter *.t -ErrorAction SilentlyContinue | Where-Object { $_.Name -like $Filter } | Sort-Object Name) {
    $lines = Get-Content $file.FullName -Encoding UTF8
    $expect = ($lines | Where-Object { $_ -match '^// expect-error: (.*)$' } | Select-Object -First 1) -replace '^// expect-error: ', ''
    if (!$expect -and (Test-Path -LiteralPath ($file.FullName + ".error"))) { $expect = (Get-Content -LiteralPath ($file.FullName + ".error") -Raw).Trim() }
    $expectLine = ($lines | Where-Object { $_ -match '^// expect-line: (\d+)$' } | Select-Object -First 1) -replace '^// expect-line: ', ''
    $absent = @($lines | Where-Object { $_ -match '^// expect-absent: (.*)$' } | ForEach-Object { $_ -replace '^// expect-absent: ', '' })
    $ll = Join-Path $work ($file.BaseName + ".ll")
    $c = Invoke-Tess @("--emit-ir", "-o", $ll, $file.FullName)
    $text = $c.Err + $c.Out
    $ok = $c.Code -ne 0 -and $c.Code -ne 124 -and $expect -and $text.Contains($expect)
    if ($ok -and $expectLine) { $ok = $text -match "line $expectLine\b" }
    foreach ($a in $absent) { if ($ok -and $text.Contains($a)) { $ok = $false } }
    $detail = if ($ok) { "" } else { "exit $($c.Code); wanted '$expect' line '$expectLine'; got: " + $text.Trim() }
    Add-Result "negative" $file.Name $ok $detail
}

foreach ($file in Get-ChildItem (Join-Path $base "expand") -Filter *.t -ErrorAction SilentlyContinue | Where-Object { $_.Name -like $Filter } | Sort-Object Name) {
    $expectedFile = [System.IO.Path]::ChangeExtension($file.FullName, ".expected")
    $c = Invoke-Tess @("--expand", $file.FullName)
    $want = (Get-Content $expectedFile -Raw -Encoding UTF8) -replace "`r`n", "`n"
    $got = (($c.Out -replace "`r`n", "`n") -split "`n" | Where-Object { $_ -notmatch '^get current directory:' }) -join "`n"
    $ok = $c.Code -eq 0 -and $want.TrimEnd() -eq $got.TrimEnd()
    Add-Result "expand" $file.Name $ok ($(if ($ok) { "" } else { "exit $($c.Code); got:`n$got" }))
}

Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
$results | Format-Table -AutoSize Group, Test, Pass, Detail -Wrap | Out-String -Width 200 | Write-Host
$failed = @($results | Where-Object { -not $_.Pass }).Count
Write-Host "passed $($results.Count - $failed) / $($results.Count)"
if ($failed -gt 0) { exit 1 }
exit 0
