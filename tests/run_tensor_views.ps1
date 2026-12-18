param([string]$Compiler = "$PSScriptRoot/../x64/Release/tess.exe")

$ErrorActionPreference = "Stop"
$ir = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString() + ".ll")
try {
    foreach ($name in "130_tensor_view", "131_add_axis", "132_tensor_view_scope", "115_tensor_slicing", "120_fortran_slice_assignment") {
        $source = "$PSScriptRoot/positive/11_tensor/$name.csec"
        & $Compiler --emit-ir $source -o $ir
        if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $name" }
        $text = Get-Content -Raw -LiteralPath $ir
        $allocations = [regex]::Matches($text, 'call ptr @malloc\(').Count
        if ($name -eq "130_tensor_view" -and ($allocations -ne 3 -or $text -match 'tensor.slice.copy')) {
            throw "Two views must add no allocations to the source header, dimensions and data"
        }
        if ($name -eq "131_add_axis" -and $allocations -ne 15) {
            throw "Expected allocations for two heap operands and three results only"
        }
        if ($name -eq "115_tensor_slicing" -and $text -notmatch 'tensor.slice.copy') {
            throw "Ordinary slices must copy"
        }
        & $Compiler --run-ir $ir
        if ($LASTEXITCODE -ne 0) { throw "Execution failed for $name" }
    }
    foreach ($file in Get-ChildItem "$PSScriptRoot/semantic_negative/tensor_view_*.csec", "$PSScriptRoot/semantic_negative/tensor_axis_*.csec") {
        & $Compiler --emit-ir $file.FullName -o $ir
        if ($LASTEXITCODE -ne 1) { throw "Expected compile error for $file" }
    }
    foreach ($name in "tensor_view_bounds", "tensor_axis_size") {
        & $Compiler --emit-ir "$PSScriptRoot/runtime_negative/$name.csec" -o $ir
        if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $name" }
        & $Compiler --run-ir $ir
        if ($LASTEXITCODE -ne 1) { throw "Expected runtime failure for $name" }
    }
} finally {
    Remove-Item -LiteralPath $ir -ErrorAction SilentlyContinue
}
