# Run in a Visual Studio x86 developer PowerShell with static MFC and Python/Pillow.
$ErrorActionPreference = 'Stop'
$source = Split-Path $PSScriptRoot
$run = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ("comic-chat-art-" + [guid]::NewGuid()))
Push-Location $source
try {
    & nmake /nologo /f chat.mak 'CFG=chat - Win32 Release'
    if ($LASTEXITCODE) { throw 'Release build failed' }
    $obj = Join-Path $run.FullName 'avb-render.obj'
    $probe = Join-Path $run.FullName 'avb-render.exe'
    & cl /nologo /std:c++latest /MT /O2 /EHsc /Zc:strictStrings- /DWIN32 /D_WINDOWS /D_MBCS /DNDEBUG /I. /I..\..\original\inc "/Fo$obj" /c tests\avb-render.cpp
    if ($LASTEXITCODE) { throw 'Could not compile the avatar test' }
    $libs = 'uuid.lib secur32.lib comctl32.lib ole32.lib oleaut32.lib oldnames.lib wsock32.lib shell32.lib winmm.lib imm32.lib winspool.lib comdlg32.lib oledlg.lib wininet.lib zlib.lib'.Split(' ')
    $linkArgs = @('/nologo', '/subsystem:console', '/machine:I386', '/force:multiple', '/incremental:no',
        '/nodefaultlib:libc', '/libpath:..\..\original\lib\i386', "/libpath:$($env:VCToolsInstallDir)ATLMFC\lib\spectre\x86", "/out:$probe", $obj)
    $linkArgs += @(Get-ChildItem Release\*.obj | ForEach-Object FullName)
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
