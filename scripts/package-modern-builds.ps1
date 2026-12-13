[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$SourceRevision,
    [string]$SourceRepositoryUrl,
    [Parameter(Mandatory = $true)][string]$ZigLicense,
    # Unpacked libjxl x64 Windows release: CChat.exe rebuilds its JPEG XL paintings with jxl.dll.
    [Parameter(Mandatory = $true)][string]$JxlRoot
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $repoRoot 'out\modern-builds'
}
elseif (-not [IO.Path]::IsPathRooted($OutputDirectory)) {
    $OutputDirectory = Join-Path $repoRoot $OutputDirectory
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)

if (-not $SourceRevision) {
    $SourceRevision = (& git -C $repoRoot rev-parse HEAD).Trim()
    if ($LASTEXITCODE -ne 0) {
        throw 'Could not determine the source revision.'
    }
}
if (-not $SourceRepositoryUrl) {
    $SourceRepositoryUrl = (& git -C $repoRoot remote get-url origin).Trim()
    if ($LASTEXITCODE -ne 0) {
        throw 'Could not determine the source repository URL.'
    }
    if ($SourceRepositoryUrl -match '^git@github\.com:(.+?)(?:\.git)?$') {
        $SourceRepositoryUrl = "https://github.com/$($Matches[1])"
    }
    elseif ($SourceRepositoryUrl.EndsWith('.git')) {
        $SourceRepositoryUrl = $SourceRepositoryUrl.Substring(0, $SourceRepositoryUrl.Length - 4)
    }
}
$SourceRepositoryUrl = $SourceRepositoryUrl.TrimEnd('/')
$jxlDlls = @('jxl.dll', 'jxl_cms.dll', 'brotlicommon.dll', 'brotlidec.dll', 'brotlienc.dll')
$jxlLicenses = @('libjxl', 'brotli', 'highway', 'skcms')
foreach ($dll in $jxlDlls) {
    if (-not (Test-Path -LiteralPath (Join-Path $JxlRoot "bin\$dll") -PathType Leaf)) {
        throw "libjxl runtime is missing: $(Join-Path $JxlRoot "bin\$dll")"
    }
}
foreach ($thirdPartyLicense in @($ZigLicense) + @($jxlLicenses | ForEach-Object { Join-Path $JxlRoot "licenses\LICENSE.$_" })) {
    if (-not (Test-Path -LiteralPath $thirdPartyLicense -PathType Leaf)) {
        throw "Required dependency license is missing: $thirdPartyLicense"
    }
}

$stagingDirectory = Join-Path $OutputDirectory 'staging'
if (Test-Path -LiteralPath $stagingDirectory) {
    Remove-Item -LiteralPath $stagingDirectory -Recurse -Force
}
New-Item -ItemType Directory -Path $stagingDirectory -Force | Out-Null

$packages = @(
    [pscustomobject]@{
        Name = 'ComicChat-1.0-pre-unofficial-modern'
        Version = 'Comic Chat 1.0 prerelease (Beta 2), modernized'
        Executable = 'clients\classic\chat.exe'
        Art = 'clients\classic\comicart'
        Help = 'clients\classic\cchat.hlp'
        Readme = 'docs\MODERNIZATION.md'
        RuntimeFiles = @(
            'clients\classic\cchat.cnt'
            'clients\classic\log.ept'
            'clients\classic\profile.txt'
            'clients\classic\readme.gif'
            'clients\classic\readme.htm'
            'clients\classic\readme.txt'
            'clients\classic\titles.txt'
        )
    },
    [pscustomobject]@{
        Name = 'ComicChat-Reinked-x64'
        Version = 'Comic Chat: Reinked (Comic Chat 2.5 beta 1, modernized), 64-bit'
        Executable = 'clients\windows\x64\Release\CChat.exe'
        Art = 'clients\windows\comicart'
        Help = 'clients\windows\help'
        Readme = 'clients\windows\README.md'
        RuntimeFiles = @()
    }
)

foreach ($package in $packages) {
    $packageDirectory = Join-Path $stagingDirectory $package.Name
    $artDirectory = Join-Path $packageDirectory 'ComicArt'
    New-Item -ItemType Directory -Path $artDirectory -Force | Out-Null

    $executable = Join-Path $repoRoot $package.Executable
    $artSource = Join-Path $repoRoot $package.Art
    # The classic client has a WinHelp file; CChat.exe's HTML help is generated from Markdown.
    $helpFile = if ($package.Help) { Join-Path $repoRoot $package.Help } else { $null }
    $readmeFile = Join-Path $repoRoot $package.Readme
    foreach ($requiredPath in @($executable, $artSource, $helpFile, $readmeFile) | Where-Object { $_ }) {
        if (-not (Test-Path -LiteralPath $requiredPath)) {
            throw "Required package input is missing: $requiredPath"
        }
    }

    Copy-Item -LiteralPath $executable -Destination $packageDirectory
    Copy-Item -Path (Join-Path $artSource '*') -Destination $artDirectory -Recurse
    if ($helpFile -and (Test-Path -LiteralPath $helpFile -PathType Container)) {
        $helpDestination = Join-Path $packageDirectory 'Help'
        & python (Join-Path $repoRoot 'scripts\build-help.py') --source $helpFile --output $helpDestination
        if ($LASTEXITCODE -ne 0) { throw 'Could not generate the help' }
    }
    elseif ($helpFile) { Copy-Item -LiteralPath $helpFile -Destination $packageDirectory }
    Copy-Item -LiteralPath $readmeFile -Destination (Join-Path $packageDirectory 'README.md')
    Copy-Item -LiteralPath (Join-Path $repoRoot 'LICENSE') -Destination (Join-Path $packageDirectory 'LICENSE.txt')
    if ($package.Name -like 'ComicChat-Reinked-*') {
        # Alternate editions share filenames with the base editions, so keep
        # them in a separate directory rather than overwriting the originals.
        $packSource = Join-Path $repoRoot 'clients\windows\artpack1'
        $packDestination = Join-Path $packageDirectory 'ArtPack1'
        New-Item -ItemType Directory -Path $packDestination -Force | Out-Null
        $packFiles = @(Get-ChildItem -LiteralPath $packSource -File | Where-Object { $_.Extension -in '.avb', '.bgb' })
        if (-not $packFiles) { throw "Alternate art is missing from $packSource" }
        $packFiles | Copy-Item -Destination $packDestination
    }
    if ($package.Name -like 'ComicChat-Reinked-*') {
        # CChat.exe statically links the vendored Onyx ArmorTLS code.
        Copy-Item -LiteralPath (Join-Path $repoRoot 'armortls') -Destination (Join-Path $packageDirectory 'ArmorTLS-source') -Recurse
        Copy-Item -LiteralPath (Join-Path $repoRoot 'armortls\onyx\LICENSE') -Destination (Join-Path $packageDirectory 'ArmorTLS-AGPL.txt')
        Copy-Item -LiteralPath $ZigLicense -Destination (Join-Path $packageDirectory 'Zig-LICENSE.txt')
        # The 8x paintings are JPEGs losslessly recompressed as JPEG XL.
        foreach ($dll in $jxlDlls) { Copy-Item -LiteralPath (Join-Path $JxlRoot "bin\$dll") -Destination $packageDirectory }
        foreach ($name in $jxlLicenses) {
            Copy-Item -LiteralPath (Join-Path $JxlRoot "licenses\LICENSE.$name") -Destination (Join-Path $packageDirectory "$name-LICENSE.txt")
        }
    }
    foreach ($runtimeFile in $package.RuntimeFiles) {
        $runtimePath = Join-Path $repoRoot $runtimeFile
        if (-not (Test-Path -LiteralPath $runtimePath)) {
            throw "Required runtime file is missing: $runtimePath"
        }
        Copy-Item -LiteralPath $runtimePath -Destination $packageDirectory
    }

    @(
        'UNOFFICIAL ARCHIVAL BUILD'
        ''
        $package.Version
        ''
        'This is an unsigned, unsupported build of the modernized historical source.'
        'It is not an official Microsoft product release.'
        ''
        "Source: $SourceRepositoryUrl/tree/$SourceRevision"
        "Revision: $SourceRevision"
        "Built (UTC): $([DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ'))"
        ''
        'There is no installer. Extract the entire directory and run the executable'
        'in place so that the bundled ComicArt directory remains beside it.'
    ) | Set-Content -LiteralPath (Join-Path $packageDirectory 'UNOFFICIAL-BUILD.txt') -Encoding ascii

    $zipPath = Join-Path $OutputDirectory "$($package.Name).zip"
    if (Test-Path -LiteralPath $zipPath) {
        Remove-Item -LiteralPath $zipPath -Force
    }
    Compress-Archive -LiteralPath $packageDirectory -DestinationPath $zipPath -CompressionLevel Optimal
}

$hashLines = Get-ChildItem -LiteralPath $OutputDirectory -Filter '*.zip' |
    Sort-Object Name |
    ForEach-Object {
        $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        "$hash  $($_.Name)"
    }
$hashLines | Set-Content -LiteralPath (Join-Path $OutputDirectory 'SHA256SUMS.txt') -Encoding ascii

Remove-Item -LiteralPath $stagingDirectory -Recurse -Force
Write-Host "Created archival packages in $OutputDirectory"
