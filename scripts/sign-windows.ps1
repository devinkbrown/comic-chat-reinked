# SPDX-License-Identifier: MIT
# Signs Windows programs with Authenticode when a code-signing certificate is
# configured: WINDOWS_SIGNING_PFX (the .pfx in base64) and
# WINDOWS_SIGNING_PASSWORD. Without one it does nothing, and SmartScreen
# warns on first launch as before.
# Usage: sign-windows.ps1 FILE...
param([Parameter(ValueFromRemainingArguments = $true)][string[]]$Files)
$ErrorActionPreference = 'Stop'
if (-not $env:WINDOWS_SIGNING_PFX) {
    Write-Host 'No code-signing certificate is configured: not signed'
    exit 0
}
$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" |
    Sort-Object FullName -Descending | Select-Object -First 1
if (-not $signtool) { throw 'signtool.exe was not found' }
$pfx = Join-Path $env:RUNNER_TEMP 'signing.pfx'
try {
    [IO.File]::WriteAllBytes($pfx, [Convert]::FromBase64String($env:WINDOWS_SIGNING_PFX))
    foreach ($file in $Files) {
        & $signtool.FullName sign /fd SHA256 /td SHA256 /tr 'http://timestamp.digicert.com' `
            /f $pfx /p $env:WINDOWS_SIGNING_PASSWORD $file
        if ($LASTEXITCODE -ne 0) { throw "Could not sign $file" }
        & $signtool.FullName verify /pa $file
        if ($LASTEXITCODE -ne 0) { throw "The signature on $file does not verify" }
    }
} finally {
    Remove-Item -Force -ErrorAction SilentlyContinue $pfx
}
