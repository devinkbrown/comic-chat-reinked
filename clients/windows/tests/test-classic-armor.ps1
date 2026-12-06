# Run in an x64 Visual Studio developer shell with static MFC installed.
param([string]$ArmorLibrary, [string]$Zig = 'zig')
$ErrorActionPreference = 'Stop'
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') { throw 'Use an x64 Visual Studio developer shell.' }
$source = Split-Path $PSScriptRoot
$run = New-Item -ItemType Directory (Join-Path ([IO.Path]::GetTempPath()) ('comic-chat-armor-' + [guid]::NewGuid()))
if ($ArmorLibrary) { $ArmorLibrary = (Resolve-Path -LiteralPath $ArmorLibrary).Path }
Push-Location $run.FullName
try {
    if (!$ArmorLibrary) {
        $ArmorLibrary = Join-Path $run.FullName 'comic_chat_armor.lib'
        & python (Join-Path $source '..\..\armortls\build.py') --zig $Zig --static --target x86_64-windows-msvc --output $ArmorLibrary
        if ($LASTEXITCODE) { throw 'ArmorTLS x64 build failed' }
    }
    & cl /nologo /std:c++latest /MT /O2 /EHsc /DWIN32 /D_WINDOWS /D_MBCS /DNDEBUG /DCOMIC_CHAT_HAS_ARMORTLS "/I$source" (Join-Path $source 'classic_irc_transport.cpp') (Join-Path $PSScriptRoot 'irc-armor.cpp') /Fe:irc-armor.exe /link /subsystem:console $ArmorLibrary crypt32.lib advapi32.lib ntdll.lib ws2_32.lib
    if ($LASTEXITCODE) { throw 'Native MFC ArmorTLS fixture build failed' }
    & python (Join-Path $PSScriptRoot 'irc-armor.py') (Join-Path $run.FullName 'irc-armor.exe')
    if ($LASTEXITCODE) { throw 'Native MFC ArmorTLS fixture failed' }
} finally {
    Pop-Location
    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    if ($run.Parent.FullName.TrimEnd('\') -eq $tempRoot -and $run.Name -match '^comic-chat-armor-[0-9a-f-]{36}$') {
        Remove-Item -LiteralPath $run.FullName -Recurse -Force
    }
}
