# Run in a Visual Studio x64 developer PowerShell with static MFC, Python/Pillow and Zig.
param([string]$Zig = 'zig')
$ErrorActionPreference = 'Stop'
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') { throw 'CChat.exe is 64-bit only: use an x64 Visual Studio developer shell.' }
$source = Split-Path $PSScriptRoot
$run = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ("comic-chat-art-" + [guid]::NewGuid()))
Push-Location $source
try {
    & nmake /nologo /f chat.mak 'CFG=chat - x64 Release' "ARMOR_ZIG=$Zig"
    if ($LASTEXITCODE) { throw 'Release build failed' }
    $obj = Join-Path $run.FullName 'avb-render.obj'
    $probe = Join-Path $run.FullName 'avb-render.exe'
    & cl /nologo /std:c++latest /MT /O2 /EHsc /Zc:strictStrings- /DWIN32 /D_WINDOWS /D_MBCS /DNDEBUG /I. /I..\..\original\inc "/Fo$obj" /c tests\avb-render.cpp
    if ($LASTEXITCODE) { throw 'Could not compile the avatar test' }
    $libs = 'uuid.lib secur32.lib comctl32.lib ole32.lib oleaut32.lib oldnames.lib wsock32.lib ws2_32.lib shell32.lib winmm.lib imm32.lib winspool.lib comdlg32.lib oledlg.lib wininet.lib iphlpapi.lib crypt32.lib advapi32.lib ntdll.lib'.Split(' ')
    # The art's zlib decompression comes from ArmorTLS (armortls/inflate.zig).
    $libs += 'x64\Release\comic_chat_armor.lib'
    # The 8x paintings are JPEG XL rebuilding JPEG: chat.mak takes libjxl from
    # JXL_ROOT and copies its DLLs to x64\Release. Without them the probe would
    # quietly draw the base art, so put them beside it.
    if (!$env:JXL_ROOT) { throw 'Set JXL_ROOT to an unpacked libjxl x64 Windows release.' }
    $libs += @((Join-Path $env:JXL_ROOT 'lib\jxl.lib'), 'delayimp.lib', '/DELAYLOAD:jxl.dll')
    Get-ChildItem x64\Release\*.dll | Copy-Item -Destination $run.FullName
    $linkArgs = @('/nologo', '/subsystem:console', '/machine:AMD64', '/force:multiple', '/incremental:no',
        '/nodefaultlib:libc', "/libpath:$($env:VCToolsInstallDir)ATLMFC\lib\spectre\x64", "/out:$probe", $obj)
    $linkArgs += @(Get-ChildItem x64\Release\*.obj | ForEach-Object FullName)
    $response = Join-Path $run.FullName 'link.rsp'
    ($linkArgs + $libs) | ForEach-Object { '"' + $_ + '"' } | Set-Content -LiteralPath $response -Encoding ascii
    & link "@$response"
    if ($LASTEXITCODE) { throw 'Could not link the avatar test' }
    & $probe --hostile $run.FullName
    if ($LASTEXITCODE) { throw 'Decoder rejection tests failed' }
    & $probe --corpus ComicArt artpack1
    if ($LASTEXITCODE) { throw 'Shipped art no longer loads' }
    & $probe --balloon-dpi
    if ($LASTEXITCODE) { throw 'Balloon width regression failed' }
    # Member-list portraits come from the color faces, not the grayscale icons.
    foreach ($name in 'anna', 'bolo') {
        & $probe --portrait "comicart\$name.avb" color
        if ($LASTEXITCODE) { throw "Member portrait for $name is not in color" }
    }
    & python ..\..\scripts\test_remaster_comic_art.py --native-probe $probe
    if ($LASTEXITCODE) { throw 'Avatar GDI regression failed' }
} finally {
    Pop-Location
    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    if ($run.Parent.FullName.TrimEnd('\') -eq $tempRoot -and $run.Name -match '^comic-chat-art-[0-9a-f-]{36}$') {
        Remove-Item -LiteralPath $run.FullName -Recurse -Force
    }
}
