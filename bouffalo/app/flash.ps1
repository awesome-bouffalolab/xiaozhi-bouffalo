param([ValidatePattern('^COM[1-9][0-9]*$')][string]$Port='COM7',[switch]$Check)
$ErrorActionPreference='Stop'
# Windows PowerShell may inherit a PowerShell 7 module path without Get-FileHash.
function Get-LayoutDigest([string]$Path) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        return [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($Path))).Replace('-', '')
    } finally { $sha.Dispose() }
}

function Test-FlashLayout {
    # This convenience command is only for the known BL616CLDK 4 MiB layout.
    # Fail closed if the generated partition table or flash destinations changed.
    $out = Join-Path $PSScriptRoot 'build\build_out'
    $firmware = Join-Path $out 'xiaozhi_app_bl616cl.bin'
    $config = Join-Path $PSScriptRoot 'build\flash_prog_cfg.ini'
    $pt = Join-Path $out 'partition.bin'
    if (-not (Test-Path -LiteralPath $firmware -PathType Leaf) -or
        -not (Test-Path -LiteralPath $config -PathType Leaf) -or
        -not (Test-Path -LiteralPath $pt -PathType Leaf)) { throw 'Build the app before flashing.' }
    $size = (Get-Item -LiteralPath $firmware).Length
    if ($size -lt 4096 -or $size -gt 0x200000 -or
        (Get-LayoutDigest $pt) -ne '99C055A2A7279C04D989A2A270106D2E2584A2D5773B57E40B3AF0D87F623D12' -or
        (Get-LayoutDigest $config) -ne '387B76661327BF76118F21452E7B4DCACC4BB2F3B3F1C2877B3DCAF81D1025BC') {
        throw 'Unexpected firmware size, flash configuration or partition table. Nothing flashed.'
    }
}

Test-FlashLayout
if ($Check) {Write-Host 'PASS app firmware and partition layout. No serial device opened.'; exit 0}
Write-Host "Flashing the standalone app to $Port. On boot it can join Wi-Fi and start microphone streaming."
Push-Location -LiteralPath $PSScriptRoot
try {
    & "$PSScriptRoot\..\bouffalo_sdk\tools\make\make.exe" flash CHIP=bl616cl BOARD=bl616cldk "COMX=$Port"
    if ($LASTEXITCODE) { throw 'Flash failed' }
} finally { Pop-Location }
