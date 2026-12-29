param(
    [string]$Compiler = ".\x64\Debug\tess.exe",
    [string]$Clang = "C:\Program Files\LLVM\bin\clang.exe",
    [string]$RuntimeLib = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$compilerPath = if ([System.IO.Path]::IsPathRooted($Compiler)) { $Compiler } else { Join-Path $repoRoot $Compiler }
$selfhostSource = Join-Path $PSScriptRoot "csec_compiler.csec"
$inputSource = Join-Path $PSScriptRoot "input.csec"
$llvmSubsetSource = Join-Path $PSScriptRoot "llvm_subset.csec"
$binDir = Join-Path $repoRoot ".worklog/validation/bootstrap"
$selfhostExe = Join-Path $binDir "csec_selfhost_bootstrap.exe"
$bootInputLl = Join-Path $binDir "boot_input.ll"
$bootSubsetAst = Join-Path $binDir "boot_subset.ast"
$bootSubsetLl = Join-Path $binDir "boot_subset.ll"
$bootSubsetExe = Join-Path $binDir "csec_selfhost_subset.exe"
$selfhostSourceRoot = Join-Path $PSScriptRoot "src"
$selfhostImportEntry = Join-Path $selfhostSourceRoot "compiler.csec"
$bootParserAst = Join-Path $binDir "boot_parser.ast"
$bootIrgenAst = Join-Path $binDir "boot_irgen.ast"
$bootSelfhostTokenLen = Join-Path $binDir "boot_selfhost.tokenlen"
$bootImportEntryAst = Join-Path $binDir "boot_import_entry.ast"

if (-not (Test-Path $compilerPath)) {
    Write-Error "Compiler not found: $compilerPath"
}
if (-not (Test-Path $Clang)) {
    Write-Error "Clang not found: $Clang"
}
$runtimeLibPath = $RuntimeLib
if ($runtimeLibPath.Length -eq 0) {
    $runtimeLibPath = Join-Path (Split-Path -Parent $compilerPath) "System.Native.lib"
}
if ($runtimeLibPath.Length -gt 0 -and -not [System.IO.Path]::IsPathRooted($runtimeLibPath)) {
    $runtimeLibPath = Join-Path $repoRoot $runtimeLibPath
}
if ($runtimeLibPath.Length -gt 0 -and -not (Test-Path $runtimeLibPath)) {
    Write-Error "Runtime library not found: $runtimeLibPath"
}

powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "verify_selfhost.ps1") -Compiler $Compiler
if ($LASTEXITCODE -ne 0) {
    Write-Error "Selfhost verification failed."
}

New-Item -ItemType Directory -Path $binDir -Force | Out-Null

function Invoke-Checked {
    param(
        [string]$FilePath,
        [string[]]$Arguments,
        [int]$ExpectedExitCode = 0
    )

    $output = & $FilePath @Arguments 2>&1 | Out-String
    $exitCode = $LASTEXITCODE
    if ($output.Length -gt 0) {
        Write-Host $output.TrimEnd()
    }
    if ($exitCode -ne $ExpectedExitCode) {
        Write-Error "Command failed with exit code $exitCode, expected $ExpectedExitCode`: $FilePath $($Arguments -join ' ')"
    }
}

function Invoke-CheckedWithRetry {
    param(
        [string]$FilePath,
        [string[]]$Arguments,
        [int]$ExpectedExitCode = 0
    )

    try {
        Invoke-Checked $FilePath $Arguments $ExpectedExitCode
    }
    catch {
        Start-Sleep -Seconds 2
        Invoke-Checked $FilePath $Arguments $ExpectedExitCode
    }
}

Invoke-Checked $compilerPath @("--emit-exe", $selfhostSource, "-o", $selfhostExe)
Invoke-CheckedWithRetry $selfhostExe @($inputSource, $bootInputLl, "llvm")
Invoke-CheckedWithRetry $selfhostExe @($llvmSubsetSource, $bootSubsetAst, "ast")
Invoke-CheckedWithRetry $selfhostExe @($llvmSubsetSource, $bootSubsetLl, "llvm")
Invoke-CheckedWithRetry $selfhostExe @((Join-Path $selfhostSourceRoot "parser.csec"), $bootParserAst, "ast")
Invoke-CheckedWithRetry $selfhostExe @((Join-Path $selfhostSourceRoot "ir_generator.csec"), $bootIrgenAst, "ast")
Invoke-CheckedWithRetry $selfhostExe @($selfhostSource, $bootSelfhostTokenLen, "tokenlen")
Invoke-CheckedWithRetry $selfhostExe @($selfhostImportEntry, $bootImportEntryAst, "ast")

$bootInput = Get-Content $bootInputLl -Raw
$bootAst = Get-Content $bootSubsetAst -Raw
$bootSubset = Get-Content $bootSubsetLl -Raw
$bootParserAstText = Get-Content $bootParserAst -Raw
$bootIrgenAstText = Get-Content $bootIrgenAst -Raw
$bootSelfhostTokenLenText = Get-Content $bootSelfhostTokenLen -Raw
$bootImportEntryAstText = Get-Content $bootImportEntryAst -Raw

$requiredBootContracts = @(
    "; ModuleID = 'main'",
    "declare void @csec_set_command_line_args(i32, ptr)",
    "define i32 @main(i32 ",
    "define i32 @_adjust",
    "define double @_ratio",
    "forcond:",
    "call i1 @_positive",
    "call double @_ratio"
)

foreach ($needle in $requiredBootContracts) {
    if (-not ($bootInput.Contains($needle) -or $bootSubset.Contains($needle))) {
        Write-Error "Missing bootstrap LLVM contract: $needle"
    }
}

foreach ($needle in @("Program", "Decl function ratio", "Stmt for", "Expr call target=ratio")) {
    if (-not $bootAst.Contains($needle)) {
        Write-Error "Missing bootstrap AST contract: $needle"
    }
}

foreach ($needle in @("Decl function generateAST", "Decl function generateSymbolTable")) {
    if (-not $bootParserAstText.Contains($needle)) {
        Write-Error "Missing parser selfhost AST contract: $needle"
    }
}

foreach ($needle in @("Decl function generateLLVMModule", "Decl function generateExecutionC")) {
    if (-not $bootIrgenAstText.Contains($needle)) {
        Write-Error "Missing IR generator selfhost AST contract: $needle"
    }
}

if (-not $bootSelfhostTokenLenText.StartsWith("tokens=")) {
    Write-Error "Missing aggregate selfhost token length output."
}

foreach ($needle in @("Decl function tokenize", "Decl function generateLLVMModule", "Decl function compileFile")) {
    if (-not $bootImportEntryAstText.Contains($needle)) {
        Write-Error "Missing imported selfhost AST contract: $needle"
    }
}

$clangArgs = @("-Wno-override-module", $bootSubsetLl)
if ($runtimeLibPath.Length -gt 0) {
    $clangArgs += $runtimeLibPath
}
$clangArgs += @("-o", $bootSubsetExe)
Invoke-Checked $Clang $clangArgs
Invoke-CheckedWithRetry $bootSubsetExe @() 10

$stage2Ir = Join-Path $binDir "csec_selfhost_stage2.ll"
$stage2Exe = Join-Path $binDir "csec_selfhost_stage2.exe"
Invoke-Checked $selfhostExe @($selfhostSource, $stage2Ir, "llvm")
$passes = Join-Path (Split-Path -Parent $runtimeLibPath) "System.Compiler.lib"
$manifest = [System.IO.Path]::ChangeExtension($passes, ".res")
Invoke-Checked $Clang @("-Wno-override-module", $stage2Ir, $runtimeLibPath, $passes,
    "-Xlinker", $manifest, "-o", $stage2Exe)
$stage2Subset = Join-Path $binDir "stage2_subset.ll"
Invoke-Checked $stage2Exe @($llvmSubsetSource, $stage2Subset, "llvm")
Invoke-Checked $compilerPath @("--run-ir", $stage2Subset) 10
foreach ($stage in @($selfhostExe, $stage2Exe)) {
    Invoke-Checked "python" @((Join-Path $repoRoot "tests/run_declaration_parity.py"), $compilerPath, $stage)
    $declarationsIr = "$stage.declarations.ll"
    Invoke-Checked $stage @((Join-Path $PSScriptRoot "declarations_smoke.csec"), $declarationsIr, "llvm")
    Invoke-Checked $compilerPath @("--run-ir", $declarationsIr) 22
    $savedPreference = $ErrorActionPreference
    try {
        $ErrorActionPreference = "Continue"
        $diagnostic = & $stage (Join-Path $PSScriptRoot "declarations_error.csec") "$stage.invalid.ll" llvm 2>&1 | Out-String
        $status = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $savedPreference
    }
    if ($status -ne 1 -or $diagnostic -notmatch "initializ") {
        Write-Error "Expected an uninitialized local error from $stage."
    }
}

Write-Host "Native selfhost bootstrap verification passed."
