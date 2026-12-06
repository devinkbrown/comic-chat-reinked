# Run in a Visual Studio x86 or x64 developer PowerShell with static MFC.
param(
    [ValidateSet('dcc-loopback', 'irc-send-queue', 'irc-armor', 'native-review', 'native-group', 'native-width')][string]$TestName = 'dcc-loopback',
    [string]$BuildDirectory,
    [string]$ArmorLibrary,
    [string]$ReviewLibrary,
    [string]$ReviewWidgetTestLibrary,
    [string]$RuntimeDirectory,
    [switch]$LargeDcc,
    [switch]$TestNativePoses,
    [switch]$TestNativeBalloons,
    [switch]$TestNativeViewport,
    [switch]$TestNativeContinuation,
    [switch]$TestNativeNavigation,
    [switch]$TestNativeLatinPages,
    [switch]$TestNativePair,
    [switch]$TestNativePairBinding,
    [switch]$TestNativePairView,
    [switch]$TestNativeCall,
    [switch]$TestNativeCallOnly,
    [string]$OnyxServer,
    [string]$ZlibLibrary,
    [string]$Zig = 'zig'
)
$ErrorActionPreference = 'Stop'
if ($LargeDcc -and $TestName -ne 'dcc-loopback') { throw 'LargeDcc requires the dcc-loopback fixture.' }
if ($TestNativePairView) { $TestNativePairBinding=$true }
if ($TestNativePairBinding) { $TestNativePair=$true }
if ($TestNativePair) { $TestNativeLatinPages=$true }
if ($TestNativeLatinPages) { $TestNativeNavigation=$true }
if ($TestNativeNavigation) { $TestNativeContinuation = $true }
if ($TestNativeContinuation) { $TestNativeViewport = $true }
if ($TestNativeViewport) { $TestNativeBalloons = $true }
if ($TestNativeBalloons) {
    if ($TestName -ne 'native-group') {throw 'Private balloon checks use the native group fixture.'}
    $TestNativePoses = $true
}
$is64 = $env:VSCMD_ARG_TGT_ARCH -eq 'x64'
if ($TestName -eq 'irc-armor' -and !$is64) { throw 'ArmorTLS requires an x64 build.' }
if ($TestName -in @('native-review','native-group') -and (!$is64 -or !$ReviewLibrary -or !$ReviewWidgetTestLibrary -or !$BuildDirectory -or !$OnyxServer)) {
    throw 'Native device review needs x64, its isolated MFC build directory, both review import libraries and the pinned Onyx daemon.'
}
if ($ReviewLibrary) { $ReviewLibrary = (Resolve-Path -LiteralPath $ReviewLibrary).Path }
if ($ReviewWidgetTestLibrary) { $ReviewWidgetTestLibrary = (Resolve-Path -LiteralPath $ReviewWidgetTestLibrary).Path }
$source = Split-Path $PSScriptRoot
if ($OnyxServer) { $OnyxServer = (Resolve-Path -LiteralPath $OnyxServer).Path }
if ($ArmorLibrary) { $ArmorLibrary = (Resolve-Path -LiteralPath $ArmorLibrary).Path }
if ($ZlibLibrary) { $ZlibLibrary = (Resolve-Path -LiteralPath $ZlibLibrary).Path }
$run = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ("comic-chat-net-" + [guid]::NewGuid()))
Push-Location $source
try {
    $arch = if ($is64) { 'x64' } else { 'x86' }
    $platform = if ($is64) { 'x64' } else { 'Win32' }
    $machine = if ($is64) { 'AMD64' } else { 'I386' }
    if (!$BuildDirectory) { $BuildDirectory = if ($is64) { '.\x64\Release' } else { '.\Release' } }
    $makeArgs = @('/nologo', '/f', 'chat.mak', "CFG=chat - $platform Release", "OUTDIR=$BuildDirectory", "INTDIR=$BuildDirectory")
    if ($TestName -eq 'native-group') { $makeArgs += 'NATIVE_GROUP_ACCEPTANCE=1' }
    if ($TestNativePoses) {
        if ($TestName -ne 'native-group') { throw 'Native pose tests require native-group.' }
        $makeArgs += 'NATIVE_POSE_ACCEPTANCE=1'
        $art = New-Item -ItemType Directory -Path (Join-Path $run.FullName 'ComicArt')
        $artRoot = if ($RuntimeDirectory) { (Resolve-Path -LiteralPath $RuntimeDirectory).Path } else { $source }
        Copy-Item -LiteralPath (Join-Path $artRoot 'ComicArt/bolo.avb') -Destination $art.FullName
    }
    if ($TestNativeLatinPages) { $makeArgs += 'NATIVE_LATIN_PAGE_ACCEPTANCE=1' }
    if ($TestNativeNavigation) { $makeArgs += 'NATIVE_NAVIGATION_ACCEPTANCE=1' }
    if ($TestNativeViewport) { $makeArgs += 'NATIVE_VIEWPORT_ACCEPTANCE=1' }
    if ($TestNativePairView) { $makeArgs += 'NATIVE_PAIR_VIEW_ACCEPTANCE=1' }
    if ($ReviewLibrary) { $makeArgs += "ONYX_REVIEW_LIB=$ReviewLibrary" }
    if ($ArmorLibrary) { $makeArgs += @("ARMORTLS_LIB=$ArmorLibrary", 'ARMORTLS_DEP=') }
    if ($ZlibLibrary) { $makeArgs += "ZLIB_LIB=$ZlibLibrary" }
    if ($is64) { $makeArgs += "ARMOR_ZIG=$Zig" }
    & nmake @makeArgs
    if ($LASTEXITCODE) { throw 'Release build failed' }

    if ($TestName -eq 'native-width') {
        # A real x64 module handle with zero low 32 bits exercises the old BOOL conversion.
        $base = if ($is64) { '0x500000000' } else { '0x55000000' }
        $entry = if ($is64) { 'InternetCanonicalizeUrlA' } else { 'InternetCanonicalizeUrlA=_InternetCanonicalizeUrlA@16' }
        $moduleObject = Join-Path $run.FullName 'width-module.obj'
        $moduleBinary = Join-Path $run.FullName 'width-module.dll'
        & cl /nologo /O2 "/Fo$moduleObject" /c tests\native-width-module.c
        if ($LASTEXITCODE) { throw 'Width fixture module compilation failed' }
        & link /nologo /dll /noentry /nodefaultlib /fixed /dynamicbase:no "/machine:$machine" "/base:$base" "/export:$entry" "/out:$moduleBinary" $moduleObject
        if ($LASTEXITCODE) { throw 'Width fixture module link failed' }
    }
    $testObject = Join-Path $run.FullName "$TestName.obj"
    $binary = Join-Path $run.FullName "$TestName.exe"
    $defines = @()
    if ($TestNativePair) { $defines += '/DCOMIC_CHAT_NATIVE_PAIR_TEST' }
    if ($TestNativePairBinding) { $defines += '/DCOMIC_CHAT_NATIVE_PAIR_BINDING' }
    if ($TestNativePairView) { $defines += '/DCOMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE' }
    if ($TestNativeLatinPages) { $defines += '/DCOMIC_CHAT_NATIVE_LATIN_PAGES' }
    if ($TestNativeContinuation) { $defines += '/DCOMIC_CHAT_NATIVE_CONTINUATION_TEST' }
    if ($TestNativeBalloons) { $defines += '/DCOMIC_CHAT_NATIVE_BALLOON_TEST' }
    if ($TestNativePoses) { $defines += '/DCOMIC_CHAT_NATIVE_POSE_ACCEPTANCE' }
    if ($is64) { $defines += '/DCOMIC_CHAT_HAS_ARMORTLS' }
    if ($ReviewLibrary) { $defines += '/DCOMIC_CHAT_NATIVE_DEVICE_REVIEW' }
    if ($TestName -eq 'irc-armor') { $defines += '/DCOMIC_CHAT_FULL_CLIENT_TEST' }
    & cl /nologo /std:c++latest /MT /O2 /EHsc /Zc:strictStrings- /DWIN32 /D_WINDOWS /D_MBCS /DNDEBUG @defines /I. /I..\..\original\inc "/Fo$testObject" /c "tests\$TestName.cpp"
    if ($LASTEXITCODE) { throw 'Test compilation failed' }

    $linkArgs = @('/nologo', '/subsystem:console', "/machine:$machine", '/FORCE:MULTIPLE', '/incremental:no',
        '/nodefaultlib:libc', "/LIBPATH:$($env:VCToolsInstallDir)ATLMFC\lib\spectre\$arch", "/out:$binary", $testObject)
    if ($TestNativeBalloons) {
        $units = @('tests/native-balloon-reference.cpp')
        if ($TestNativeContinuation -and !$TestNativeNavigation) { $units += 'onyx_native/private_continuation.cpp' }
        if (!$TestNativeViewport) { $units += 'onyx_native/private_balloon.cpp' }
        foreach ($unit in $units) {
            $obj=Join-Path $run.FullName ([IO.Path]::GetFileNameWithoutExtension($unit)+'.obj')
            & cl /nologo /std:c++latest /MT /O2 /EHsc /Zc:strictStrings- /DWIN32 /D_WINDOWS /D_MBCS /DNDEBUG @defines /I. /I..\..\original\inc "/Fo$obj" /c $unit
            if ($LASTEXITCODE) {throw 'Private balloon fixture compilation failed'}
            $linkArgs += $obj
        }
    }
    $linkArgs += @(Get-ChildItem -LiteralPath $BuildDirectory -Filter '*.obj' |
        Where-Object { ($TestNativeViewport -or $env:NATIVE_VIEWPORT_ACCEPTANCE -eq '1' -or $_.Name -ne 'private_balloon.obj') -and
                       ($TestNativeNavigation -or $env:NATIVE_NAVIGATION_ACCEPTANCE -eq '1' -or $_.Name -ne 'private_continuation.obj') } | ForEach-Object FullName)
    $linkArgs += 'uuid.lib secur32.lib comctl32.lib ole32.lib oleaut32.lib oldnames.lib wsock32.lib shell32.lib winmm.lib imm32.lib winspool.lib comdlg32.lib oledlg.lib wininet.lib'.Split(' ')
    if ($is64) {
        if (!$ArmorLibrary) { $ArmorLibrary = Join-Path $BuildDirectory 'comic_chat_armor.lib' }
        $linkArgs += @($ArmorLibrary, 'crypt32.lib', 'advapi32.lib', 'ntdll.lib')
    } else { $linkArgs += '/LIBPATH:..\..\original\lib\i386' }
    if (!$ZlibLibrary) { $ZlibLibrary = 'zlib.lib' }
    if ($ReviewLibrary) { $linkArgs += @($ReviewLibrary, $ReviewWidgetTestLibrary) }
    $linkArgs += $ZlibLibrary
    $response = Join-Path $run.FullName 'link.rsp'
    $linkArgs | ForEach-Object { '"' + $_ + '"' } | Set-Content -LiteralPath $response -Encoding ascii
    & link "@$response"
    if ($LASTEXITCODE) { throw 'Test link failed' }

    $nativeClient = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'CChat.exe')).Path
    $pythonExecutable = (Get-Command python -CommandType Application | Select-Object -First 1).Source
    if ($RuntimeDirectory) {
        if ($TestName -ne 'native-group') { throw 'Runtime isolation is implemented for native-group.' }
        $runtimePath = (Resolve-Path -LiteralPath $RuntimeDirectory).Path
        $widgetDll = [IO.Path]::ChangeExtension($ReviewWidgetTestLibrary, '.dll')
        Copy-Item -LiteralPath $widgetDll -Destination $run.FullName
    }
    Set-Location $run.FullName
    if ($TestName -eq 'irc-armor') {
        & python (Join-Path $PSScriptRoot 'irc-armor.py') $binary --room-policy --native-client $nativeClient
    } elseif ($TestName -eq 'native-group') {
        $poseFlags = @()
        if ($TestNativePoses) { $poseFlags += '--native-poses' }
        if ($TestNativeBalloons) { $poseFlags += '--native-balloons' }
        if ($TestNativeLatinPages) { $poseFlags += '--native-latin-pages' }
        if ($TestNativePair) { $poseFlags += '--native-pair' }
        if ($TestNativePairBinding) { $poseFlags += '--native-pair-binding' }
        if ($TestNativePairView) { $poseFlags += '--native-pair-view' }
        if ($TestNativeNavigation) { $poseFlags += '--native-navigation' }
        if ($TestNativeContinuation) { $poseFlags += '--native-continuation' }
        if ($TestNativeViewport) { $poseFlags += '--native-viewport' }
        if ($TestNativeCall -or $TestNativeCallOnly) { $poseFlags += '--native-call' }
        if ($TestNativeCallOnly) { $poseFlags += '--native-call-only' }
        if ($RuntimeDirectory) {
            $savedPath, $savedPlugins, $savedExpected = $env:PATH, $env:QT_PLUGIN_PATH, $env:COMIC_CHAT_EXPECT_RUNTIME
            try {
                $env:PATH = "$runtimePath;$env:SystemRoot\System32"
                $env:QT_PLUGIN_PATH = $runtimePath
                $env:COMIC_CHAT_EXPECT_RUNTIME = $runtimePath
                & $pythonExecutable (Join-Path $PSScriptRoot 'live-native-group.py') $OnyxServer $binary @poseFlags
            } finally {
                $env:PATH, $env:QT_PLUGIN_PATH, $env:COMIC_CHAT_EXPECT_RUNTIME = $savedPath, $savedPlugins, $savedExpected
            }
        } else {
            & $pythonExecutable (Join-Path $PSScriptRoot 'live-native-group.py') $OnyxServer $binary @poseFlags
        }
    } elseif ($TestName -eq 'native-review') {
        & python (Join-Path $PSScriptRoot 'live-onyx-account.py') $OnyxServer $binary
    } elseif ($TestName -eq 'dcc-loopback') {
        $dccArgs = @('--client', $nativeClient)
        if ($LargeDcc) { $dccArgs += '--large' }
        & $binary @dccArgs
    } else { & $binary }
    if ($LASTEXITCODE) { throw "$TestName failed with exit code $LASTEXITCODE" }
    if ($TestName -eq 'irc-armor' -and $OnyxServer) {
        & python (Join-Path $PSScriptRoot 'live-onyx-account.py') $OnyxServer $binary $nativeClient
        if ($LASTEXITCODE) { throw 'Native Onyx account interoperability failed' }
    }
} finally {
    Pop-Location
    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    if ($run.Parent.FullName.TrimEnd('\') -eq $tempRoot -and $run.Name -match '^comic-chat-net-[0-9a-f-]{36}$') {
        Remove-Item -LiteralPath $run.FullName -Recurse -Force
    }
}
