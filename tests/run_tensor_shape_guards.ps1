param([string]$Compiler = "$PSScriptRoot/../x64/Release/tess.exe")

$ErrorActionPreference = "Stop"
$ir = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString() + ".ll")
try {
    foreach ($case in "shared_dimension", "unrelated_dimensions", "branch_mutation", "transpose") {
        $source = "$PSScriptRoot/semantic_positive/tensor_shape_$case.csec"
        & $Compiler --emit-ir $source -o $ir
        if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $case" }
        $guard = Select-String -LiteralPath $ir -Pattern 'tensor.axis.fail:' -Quiet
        if ($guard -ne ($case -in "unrelated_dimensions", "branch_mutation")) { throw "Unexpected guard presence for $case" }
        & $Compiler --run-ir $ir
        if ($LASTEXITCODE -ne 0) { throw "Execution failed for $case" }
    }
    $ErrorActionPreference = "Continue"
    $diagnostic = & $Compiler --emit-ir "$PSScriptRoot/semantic_negative/tensor_shape_transpose_identity.csec" -o $ir 2>&1
    $ErrorActionPreference = "Stop"
    if ($LASTEXITCODE -ne 1 -or "$diagnostic" -notmatch "tensor return: cannot prove tensor axis 1 matches ':_n'") {
        throw "Expected a rejected transpose return shape, got $diagnostic"
    }
    $diagnostic = & $Compiler --run "$PSScriptRoot/runtime_negative/tensor_shape_conflict.csec"
    if ($LASTEXITCODE -ne 1 -or "$diagnostic" -notmatch 'multiply .*:_k.*argument 1 axis 2 = 3, argument 2 axis 1 = 4') {
        throw "Expected runtime shape conflict, got $diagnostic"
    }
} finally {
    Remove-Item -LiteralPath $ir -ErrorAction SilentlyContinue
}
