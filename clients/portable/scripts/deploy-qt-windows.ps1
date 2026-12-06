[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Executable,

    [Parameter(Mandatory = $true)]
    [string]$QtBin,

    [ValidateSet('Auto', 'Debug', 'Release')]
    [string]$BuildMode = 'Auto'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$executablePath = [IO.Path]::GetFullPath($Executable)
$qtBinPath = [IO.Path]::GetFullPath($QtBin)
$deployTool = Join-Path $qtBinPath 'windeployqt.exe'

if (-not (Test-Path -LiteralPath $executablePath -PathType Leaf)) {
    throw "Qt application executable not found: $executablePath"
}
if (-not (Test-Path -LiteralPath $deployTool -PathType Leaf)) {
    throw "windeployqt.exe not found in Qt bin directory: $qtBinPath"
}

$mode = $BuildMode
if ($mode -eq 'Auto') {
    # Debug Qt links import names such as Qt6Networkd.dll. Inspecting the PE
    # imports works for both single- and multi-configuration build layouts.
    $exeBytes = [IO.File]::ReadAllBytes($executablePath)
    $exeText = [Text.Encoding]::ASCII.GetString($exeBytes)
    if ($exeText -match 'Qt6[A-Za-z0-9]+d\.dll') {
        $mode = 'Debug'
    }
    else {
        $mode = 'Release'
    }
}

# Place matching Qt DLLs, platform plugins, and the MSVC runtime beside the
# executable so it can run without the Qt SDK or its bin directory on PATH.
$modeArgument = "--$($mode.ToLowerInvariant())"
& $deployTool $modeArgument --compiler-runtime --include-plugins qoffscreen $executablePath
if ($LASTEXITCODE -ne 0) {
    throw "windeployqt failed with exit code $LASTEXITCODE"
}

$armorLicense = Join-Path $PSScriptRoot '../../../armortls/onyx/LICENSE'
Copy-Item -LiteralPath $armorLicense -Destination (Join-Path (Split-Path $executablePath -Parent) 'ArmorTLS-AGPL.txt')

Write-Host "Deployed $mode Qt runtime beside $executablePath"
