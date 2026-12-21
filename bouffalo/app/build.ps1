param([string]$ToolchainPath, [string]$PythonPath)
$ErrorActionPreference = 'Stop'
$sdk = Join-Path $PSScriptRoot '..\bouffalo_sdk'
if (!$PythonPath) { $PythonPath = (Get-Command python.exe -ErrorAction Stop).Source }
if (!$ToolchainPath) {
    $gcc = Get-Command riscv64-unknown-elf-gcc.exe -ErrorAction SilentlyContinue
    if ($gcc) { $ToolchainPath = Split-Path $gcc.Source -Parent }
}
if (!$ToolchainPath) {
    foreach ($root in @('..\..', '..\..\..\bouffalo', '..\..\..\bouffalo_internal')) {
        $config = Join-Path $PSScriptRoot "$root\.bouffalo-environment.json"
        if (Test-Path -LiteralPath $config) {
            $candidate = (Get-Content -LiteralPath $config -Raw | ConvertFrom-Json).toolchainPath
            if ($candidate -and (Test-Path -LiteralPath "$candidate\riscv64-unknown-elf-gcc.exe")) {
                $ToolchainPath = $candidate
                break
            }
        }
    }
}
if (!$ToolchainPath) { throw 'Pass -ToolchainPath pointing to the RISC-V GCC bin directory.' }
foreach ($file in @("$ToolchainPath\riscv64-unknown-elf-g++.exe", "$sdk\tools\make\make.exe",
                     "$sdk\tools\cmake\bin\cmake.exe", "$sdk\drivers\lhal\CMakeLists.txt",
                     "$sdk\components\fs\Kconfig", $PythonPath)) {
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing dependency $file" }
}
$oldPath = $env:PATH
$oldUtf8 = $env:PYTHONUTF8
Push-Location -LiteralPath $PSScriptRoot
try {
    $env:PATH = "$ToolchainPath;$sdk\tools\make;$sdk\tools\cmake\bin;$(Split-Path $PythonPath -Parent);$oldPath"
    $env:PYTHONUTF8 = '1'
    & "$sdk\tools\make\make.exe" CHIP=bl616cl BOARD=bl616cldk "PYTHON=$($PythonPath.Replace('\','/'))"
    if ($LASTEXITCODE) { throw "Build failed ($LASTEXITCODE)" }
} finally {
    Pop-Location
    $env:PATH = $oldPath
    $env:PYTHONUTF8 = $oldUtf8
}
