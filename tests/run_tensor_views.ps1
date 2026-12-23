param([string]$Compiler = "$PSScriptRoot/../x64/Release/tess.exe")

$ErrorActionPreference = "Stop"
$ir = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString() + ".ll")
try {
    foreach ($name in "130_tensor_view", "131_add_axis", "132_tensor_view_scope", "133_view_reduction", "115_tensor_slicing", "120_fortran_slice_assignment") {
        $source = "$PSScriptRoot/positive/11_tensor/$name.csec"
        & $Compiler --emit-ir $source -o $ir
        if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $name" }
        $text = Get-Content -Raw -LiteralPath $ir
        $allocations = [regex]::Matches($text, 'call ptr @malloc\(').Count
        if ($name -eq "130_tensor_view" -and ($allocations -ne 3 -or $text -match 'tensor.slice.copy')) {
            throw "Two views must add no allocations to the source header, dimensions and data"
        }
        if ($name -eq "133_view_reduction") {
            if ($text -notmatch 'tensor.view.outside' -or $text -notmatch 'view.sum.keep' -or $text -notmatch 'view.fused.keep') {
                throw "Missing view bounds proof or reduction"
            }
            foreach ($kernel in [regex]::Matches($text, '(?s)define internal double @view[.](sum|dot).*?\n}')) {
                if ($kernel.Value -match 'tensor.check' -or ($kernel.Groups[1].Value -eq 'sum' -and $kernel.Value -match '@malloc')) {
                    throw "Unexpected view check or allocation"
                }
            }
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
    foreach ($name in "tensor_view_bounds", "tensor_view_dynamic", "tensor_view_overflow", "tensor_axis_size") {
        & $Compiler --emit-ir "$PSScriptRoot/runtime_negative/$name.csec" -o $ir
        if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $name" }
        $diagnostic = & $Compiler --run-ir $ir
        if ($LASTEXITCODE -ne 1) { throw "Expected runtime failure for $name" }
        if ($name -like "tensor_view_*") {
            $expected = if ($name -eq "tensor_view_bounds") { "Tensor view index out of bounds" } else { "Tensor error: slice bounds out of range" }
            if ("$diagnostic" -notmatch $expected) { throw "Unexpected diagnostic for $name $diagnostic" }
        }
    }
} finally {
    Remove-Item -LiteralPath $ir -ErrorAction SilentlyContinue
}
