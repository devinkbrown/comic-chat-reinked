# chat.mak - modern nmake makefile for Microsoft Chat (v2.5-beta-1-modern)
# Builds CChat.exe with a current Visual Studio C++/MFC (static) toolchain,
# replacing the original NT DDK BUILD.EXE (sources/dirs) system.
# C++ sources use MSVC's latest language mode (/std:c++latest).
#
#   call "<VS>\VC\Auxiliary\Build\vcvars32.bat"
#   nmake /f chat.mak CFG="chat - Win32 Debug"      (asserts + TRACE for DebugView)
#   nmake /f chat.mak CFG="chat - Win32 Release"    (optimized, no debug asserts)
#
# Notes:
#  - Precompiled headers are intentionally disabled for robustness.
#  - The optional DLL wrappers are compiled from dlylddll.c.
#  - icchat_i.c / icchat.h are generated from base\icchat.idl via MIDL.
#  - Debug -> .\Debug\CChat.exe ; Release -> .\Release\CChat.exe.

!IF "$(CFG)" == ""
CFG=chat - Win32 Debug
!ENDIF

!IF "$(CFG)" == "chat - Win32 Release"
PLATFORM=Win32
OUTDIR=.\Release
INTDIR=.\Release
CPP_CFG=/MT /O2 /D "NDEBUG"
RSC_CFG=/d "NDEBUG"
LINK_MACHINE=I386
ATLMFC_ARCH=x86
ARTIFACT_ARCH=i386
CPP_ARCH=
ARMORTLS_DEP=
ARMORTLS_INPUT=
ARMORTLS_SYSTEM_LIBS=
!ELSEIF "$(CFG)" == "chat - x64 Release"
PLATFORM=x64
OUTDIR=.\x64\Release
INTDIR=.\x64\Release
CPP_CFG=/MT /O2 /D "NDEBUG"
RSC_CFG=/d "NDEBUG"
LINK_MACHINE=AMD64
ATLMFC_ARCH=x64
ARTIFACT_ARCH=x64
CPP_ARCH=/D "COMIC_CHAT_HAS_ARMORTLS"
ARMORTLS_DEP=ARMORTLS
ARMORTLS_INPUT="$(ARMORTLS_LIB)"
ARMORTLS_SYSTEM_LIBS=crypt32.lib advapi32.lib ntdll.lib
ARMOR_ZIG_TARGET=x86_64-windows-msvc
!ELSEIF "$(CFG)" == "chat - x64 Debug"
PLATFORM=x64
OUTDIR=.\x64\Debug
INTDIR=.\x64\Debug
CPP_CFG=/MTd /Od /D "_DEBUG"
RSC_CFG=/d "_DEBUG"
LINK_MACHINE=AMD64
ATLMFC_ARCH=x64
ARTIFACT_ARCH=x64
CPP_ARCH=/D "COMIC_CHAT_HAS_ARMORTLS"
ARMORTLS_DEP=ARMORTLS
ARMORTLS_INPUT="$(ARMORTLS_LIB)"
ARMORTLS_SYSTEM_LIBS=crypt32.lib advapi32.lib ntdll.lib
ARMOR_ZIG_TARGET=x86_64-windows-msvc
!ELSEIF "$(CFG)" == "chat - Win32 Debug"
PLATFORM=Win32
OUTDIR=.\Debug
INTDIR=.\Debug
CPP_CFG=/MTd /Od /D "_DEBUG"
RSC_CFG=/d "_DEBUG"
LINK_MACHINE=I386
ATLMFC_ARCH=x86
ARTIFACT_ARCH=i386
CPP_ARCH=
ARMORTLS_DEP=
ARMORTLS_INPUT=
ARMORTLS_SYSTEM_LIBS=
ARMOR_ZIG_TARGET=
!ELSE
PLATFORM=Win32
OUTDIR=.\Debug
INTDIR=.\Debug
CPP_CFG=/MTd /Od /D "_DEBUG"
RSC_CFG=/d "_DEBUG"
LINK_MACHINE=I386
ATLMFC_ARCH=x86
ARTIFACT_ARCH=i386
CPP_ARCH=
ARMORTLS_DEP=
ARMORTLS_INPUT=
ARMORTLS_SYSTEM_LIBS=
ARMOR_ZIG_TARGET=
!ENDIF

CPP=cl.exe
RSC=rc.exe
MIDL=midl.exe
LINK32=link.exe
PYTHON=python
ARMOR_ZIG=zig
ARMORTLS_LIB=$(OUTDIR)\comic_chat_armor.lib

# Optional account-bound device review extension. Use its import library only in
# a separate x64 output directory. The default MFC build has no Qt dependency.
NATIVE_VARIANT=base
!IF "$(ONYX_REVIEW_LIB)" != ""
NATIVE_VARIANT=device
!IF "$(ATLMFC_ARCH)" != "x64"
!ERROR Native Onyx device review requires the x64 ArmorTLS client.
!ENDIF
REVIEW_CPP=/D COMIC_CHAT_NATIVE_DEVICE_REVIEW
REVIEW_RC=/d COMIC_CHAT_NATIVE_DEVICE_REVIEW
REVIEW_LINK="$(ONYX_REVIEW_LIB)"
!ENDIF

!IF "$(NATIVE_GROUP_ACCEPTANCE)" == "1"
!IF "$(ONYX_REVIEW_LIB)" == ""
!ERROR Native protected-room acceptance requires the reviewed x64 bridge.
!ENDIF
NATIVE_VARIANT=protected
GROUP_CPP=/D COMIC_CHAT_NATIVE_GROUP_ACCEPTANCE
GROUP_RC=/d COMIC_CHAT_NATIVE_GROUP_ACCEPTANCE
!ENDIF

!IF "$(NATIVE_POSE_ACCEPTANCE)" == "1"
!IF "$(NATIVE_GROUP_ACCEPTANCE)" != "1"
!ERROR Native private poses require the protected-room acceptance build.
!ENDIF
NATIVE_VARIANT=poses
POSE_CPP=/D COMIC_CHAT_NATIVE_POSE_ACCEPTANCE
!ENDIF

!IF "$(NATIVE_VIEWPORT_ACCEPTANCE)" == "1"
!IF "$(NATIVE_POSE_ACCEPTANCE)" != "1"
!ERROR The private balloon viewport requires the protected character acceptance build.
!ENDIF
NATIVE_VARIANT=viewport
VIEW_CPP=/D COMIC_CHAT_NATIVE_VIEWPORT_ACCEPTANCE
VIEW_OBJ="$(INTDIR)\private_balloon.obj"
!ENDIF

!IF "$(NATIVE_NAVIGATION_ACCEPTANCE)" == "1"
!IF "$(NATIVE_VIEWPORT_ACCEPTANCE)" != "1"
!ERROR Private speech navigation requires the protected viewport acceptance build.
!ENDIF
NATIVE_VARIANT=navigation
NAV_CPP=/D COMIC_CHAT_NATIVE_NAVIGATION_ACCEPTANCE
NAV_OBJ="$(INTDIR)\private_continuation.obj"
!ENDIF

!IF "$(NATIVE_PAIR_VIEW_ACCEPTANCE)" == "1"
!IF "$(NATIVE_VIEWPORT_ACCEPTANCE)" != "1"
!ERROR The private two-speaker view requires the protected viewport acceptance build.
!ENDIF
PAIR_CPP=/D COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE /D COMIC_CHAT_NATIVE_PAIR_VIEW
PAIR_OBJ="$(INTDIR)\private_pair_panel.obj"
!ENDIF

!IF "$(NATIVE_LATIN_PAGE_ACCEPTANCE)" == "1"
!IF "$(NATIVE_NAVIGATION_ACCEPTANCE)" != "1"
!ERROR Extended speech pages require the gated native page navigation build.
!ENDIF
NATIVE_VARIANT=latinpages
LATIN_CPP=/D COMIC_CHAT_NATIVE_LATIN_PAGES
!ENDIF

!IF "$(NATIVE_PAIR_VIEW_ACCEPTANCE)" == "1"
NATIVE_VARIANT=$(NATIVE_VARIANT)-pair
!ENDIF

ARTINC=..\artifacts\inc
ARTLIB=..\artifacts\lib\$(ARTIFACT_ARCH)
ZLIB_LIB=zlib.lib

# /Zi is kept in both configs so Release is still debuggable (it emits a PDB but
# does not disable optimization). The MFC/CRT static libraries are selected
# automatically by the _DEBUG/NDEBUG define + /MT[d].
CPP_PROJ=/std:c++latest /nologo $(CPP_CFG) $(REVIEW_CPP) $(GROUP_CPP) $(POSE_CPP) $(VIEW_CPP) $(NAV_CPP) $(LATIN_CPP) $(PAIR_CPP) /W3 /GX /Zi /Zc:forScope- /Zc:strictStrings- /D "WIN32" /D "_WINDOWS" /D "_MBCS" $(CPP_ARCH) \
 /I "." /I "$(ARTINC)" /Fo"$(INTDIR)\\" /Fd"$(INTDIR)\\" /c

# Scripting is shared with the portable clients and written for standard C++
# (for-loop scope, conforming strings), so it does not take the legacy flags.
SCRIPT_PROJ=/std:c++latest /nologo $(CPP_CFG) /W3 /EHsc /Zi /D "WIN32" /D "_WINDOWS" $(CPP_ARCH) \
 /I "." /Fo"$(INTDIR)\\" /Fd"$(INTDIR)\\" /c

C_PROJ=/nologo $(CPP_CFG) /W3 /GX /Zi /Zc:forScope- /Zc:strictStrings- /D "WIN32" /D "_WINDOWS" /D "_MBCS" \
 /I "." /I "$(ARTINC)" /Fo"$(INTDIR)\\" /Fd"$(INTDIR)\\" /c

RSC_PROJ=/l 0x409 /fo"$(INTDIR)\chat.res" /i "." /i "$(ARTINC)" $(RSC_CFG) $(REVIEW_RC) $(GROUP_RC)

APP_MANIFEST=/manifest:embed /manifestinput:chat-dpi.manifest

LINK32_FLAGS=/nologo /subsystem:windows $(APP_MANIFEST) /FORCE:MULTIPLE /incremental:no /debug \
 /machine:$(LINK_MACHINE) /nodefaultlib:"libc" \
 /LIBPATH:"$(VCTOOLSINSTALLDIR)ATLMFC\lib\spectre\$(ATLMFC_ARCH)" /LIBPATH:"$(ARTLIB)" \
 uuid.lib secur32.lib comctl32.lib ole32.lib oleaut32.lib oldnames.lib wsock32.lib \
 shell32.lib winmm.lib imm32.lib winspool.lib comdlg32.lib oledlg.lib wininet.lib iphlpapi.lib "$(ZLIB_LIB)" \
 $(ARMORTLS_SYSTEM_LIBS) \
 /out:"$(OUTDIR)\CChat.exe"

OBJS= $(VIEW_OBJ) $(NAV_OBJ) $(PAIR_OBJ) \
	"$(INTDIR)\stdafx.obj" \
	"$(INTDIR)\dlylddll.obj" \
	"$(INTDIR)\actions.obj" \
	"$(INTDIR)\admindlg.obj" \
	"$(INTDIR)\arc.obj" \
	"$(INTDIR)\autopage.obj" \
	"$(INTDIR)\avatar.obj" \
	"$(INTDIR)\avatario.obj" \
	"$(INTDIR)\avbfile.obj" \
	"$(INTDIR)\backdrop.obj" \
	"$(INTDIR)\balloon.obj" \
	"$(INTDIR)\bbox.obj" \
	"$(INTDIR)\binddcmt.obj" \
	"$(INTDIR)\binddoc.obj" \
	"$(INTDIR)\bindipfw.obj" \
	"$(INTDIR)\binditem.obj" \
	"$(INTDIR)\bindtarg.obj" \
	"$(INTDIR)\bindview.obj" \
	"$(INTDIR)\bindauto.obj" \
	"$(INTDIR)\bodycam.obj" \
	"$(INTDIR)\ccommon.obj" \
	"$(INTDIR)\ccomp.obj" \
	"$(INTDIR)\chanprop.obj" \
	"$(INTDIR)\chat.obj" \
	"$(INTDIR)\chatbars.obj" \
	"$(INTDIR)\chatDoc.obj" \
	"$(INTDIR)\ChatItem.obj" \
	"$(INTDIR)\chatsrv.obj" \
	"$(INTDIR)\chatView.obj" \
	"$(INTDIR)\chicdial.obj" \
	"$(INTDIR)\childfrm.obj" \
	"$(INTDIR)\colordlg.obj" \
	"$(INTDIR)\coolbar.obj" \
	"$(INTDIR)\dib.obj" \
	"$(INTDIR)\doskey.obj" \
	"$(INTDIR)\filesend.obj" \
	"$(INTDIR)\fonts.obj" \
	"$(INTDIR)\format.obj" \
	"$(INTDIR)\histent.obj" \
	"$(INTDIR)\IpFrame.obj" \
	"$(INTDIR)\ircproto.obj" \
	"$(INTDIR)\ircsock.obj" \
	"$(INTDIR)\classic_irc_transport.obj" \
	"$(INTDIR)\ircv3.obj" \
	"$(INTDIR)\sysinfo.obj" \
	"$(INTDIR)\floodguard.obj" \
	"$(INTDIR)\scripting.obj" \
	"$(INTDIR)\msl.obj" \
	"$(INTDIR)\hashing.obj" \
	"$(INTDIR)\script_process.obj" \
	"$(INTDIR)\script_api.obj" \
	"$(INTDIR)\MainFrm.obj" \
	"$(INTDIR)\memblst.obj" \
	"$(INTDIR)\mfcbind.obj" \
	"$(INTDIR)\motd.obj" \
	"$(INTDIR)\notif.obj" \
	"$(INTDIR)\notipage.obj" \
	"$(INTDIR)\oleobjct.obj" \
	"$(INTDIR)\PageView.obj" \
	"$(INTDIR)\panel.obj" \
	"$(INTDIR)\print.obj" \
	"$(INTDIR)\mfcscript.obj" \
	"$(INTDIR)\mfcdialogs.obj" \
	"$(INTDIR)\proppage.obj" \
	"$(INTDIR)\protsupp.obj" \
	"$(INTDIR)\query.obj" \
	"$(INTDIR)\RoomList.obj" \
	"$(INTDIR)\rtfcmb.obj" \
	"$(INTDIR)\rtfctrl.obj" \
	"$(INTDIR)\rules.obj" \
	"$(INTDIR)\saywnd.obj" \
	"$(INTDIR)\setupdlg.obj" \
	"$(INTDIR)\sounddlg.obj" \
	"$(INTDIR)\spline.obj" \
	"$(INTDIR)\splinutl.obj" \
	"$(INTDIR)\spltchat.obj" \
	"$(INTDIR)\status.obj" \
	"$(INTDIR)\tabbar.obj" \
	"$(INTDIR)\textcore.obj" \
	"$(INTDIR)\textpose.obj" \
	"$(INTDIR)\textview.obj" \
	"$(INTDIR)\transcript.obj" \
	"$(INTDIR)\ircmodern.obj" \
	"$(INTDIR)\saycolor.obj" \
	"$(INTDIR)\titlebar.obj" \
	"$(INTDIR)\conn.obj" \
	"$(INTDIR)\uiwindows.obj" \
	"$(INTDIR)\themedlg.obj" \
	"$(INTDIR)\uitheme.obj" \
	"$(INTDIR)\traj.obj" \
	"$(INTDIR)\txtfntdg.obj" \
	"$(INTDIR)\urlutil.obj" \
	"$(INTDIR)\userinfo.obj" \
	"$(INTDIR)\userlist.obj" \
	"$(INTDIR)\utils.obj" \
	"$(INTDIR)\vector2d.obj" \
	"$(INTDIR)\webreq.obj" \
	"$(INTDIR)\whisprbx.obj" \
	"$(INTDIR)\jis2sjis.obj" \
	"$(INTDIR)\sjis2jis.obj" \
	"$(INTDIR)\mcithrd.obj" \
	"$(INTDIR)\intl.obj" \
	"$(INTDIR)\icchat_i.obj" \
	"$(INTDIR)\chat.res"

ALL : "$(OUTDIR)\CChat.exe"

# These interfaces change class layouts and callback signatures used across the
# original client. Rebuild dependants together instead of mixing object ABIs.
"$(INTDIR)\ircsock.obj" : onyx_native\group_socket.inc onyx_native\review_bridge.h onyx_native\group_wire.h

# A feature switch must invalidate both compiled code and menu resources when
# an existing object directory is reused. Only version markers are removed.
NATIVE_VARIANT_STAMP=$(INTDIR)\native-$(NATIVE_VARIANT).stamp
"$(NATIVE_VARIANT_STAMP)" :
	if not exist "$(INTDIR)" mkdir "$(INTDIR)"
	for %v in (base device protected poses viewport navigation latinpages viewport-pair navigation-pair latinpages-pair) do @if exist "$(INTDIR)\native-%v.stamp" del "$(INTDIR)\native-%v.stamp"
	@echo $(NATIVE_VARIANT)>"$(NATIVE_VARIANT_STAMP)"

"$(INTDIR)\bodycam.obj" : onyx_native\private_pose.inc onyx_native\private_pose.h avatar.h
"$(INTDIR)\ircsock.obj" : onyx_native\private_pose.h onyx_native\private_balloon.h
!IF "$(NATIVE_VIEWPORT_ACCEPTANCE)" == "1"
"$(INTDIR)\private_balloon.obj" : onyx_native\private_balloon.cpp onyx_native\private_balloon.h onyx_native\private_label.h balloon.h
	$(CPP) $(CPP_PROJ) onyx_native\private_balloon.cpp
!ENDIF

!IF "$(NATIVE_PAIR_VIEW_ACCEPTANCE)" == "1"
"$(INTDIR)\private_pair_panel.obj" : onyx_native\private_pair_panel.cpp onyx_native\private_pair_panel.h onyx_native\private_pair.h onyx_native\private_pose.h balloon.h panel_geometry.h panel_order.h
	$(CPP) $(CPP_PROJ) onyx_native\private_pair_panel.cpp
"$(INTDIR)\ircsock.obj" : onyx_native\private_pair_panel.h
!ENDIF

!IF "$(NATIVE_NAVIGATION_ACCEPTANCE)" == "1"
"$(INTDIR)\private_continuation.obj" : onyx_native\private_continuation.cpp onyx_native\private_continuation.h onyx_native\private_balloon.h onyx_native\private_label.h balloon.h
	$(CPP) $(CPP_PROJ) onyx_native\private_continuation.cpp
"$(INTDIR)\ircsock.obj" : onyx_native\private_continuation.h
!ENDIF

$(OBJS) : "$(NATIVE_VARIANT_STAMP)" classic_irc_transport.h ircsock.h chatsrv.h userinfo.h protsupp.h chicdial.h


"$(INTDIR)" :
	if not exist "$(INTDIR)/$(NULL)" mkdir "$(INTDIR)"

# ---- COM proxy from IDL (generates icchat.h + icchat_i.c at root) ----
icchat_i.c icchat.h : base\icchat.idl
	$(MIDL) /nologo /I "$(ARTINC)" /h icchat.h /iid icchat_i.c base\icchat.idl

"$(INTDIR)\dlylddll.obj" "$(INTDIR)\protsupp.obj" "$(INTDIR)\urlutil.obj" : dlylddll.h
"$(INTDIR)\urlutil.obj" : ..\artifacts-modern\core\urlutil.cpp
"$(INTDIR)\filesend.obj" : filesend.h
"$(INTDIR)\protsupp.obj" : chat_ping.h
"$(INTDIR)\arc.obj" : arc_geometry.h
"$(INTDIR)\balloon.obj" : woodring_geometry.h panel_geometry.h classic_format.h
"$(INTDIR)\format.obj" : classic_format.h
"$(INTDIR)\avatar.obj" : pose_selector.h avatar.h
"$(INTDIR)\avbfile.obj" : avatar.h
"$(INTDIR)\avbfile.obj" "$(INTDIR)\dib.obj" : asset_limits.h
"$(INTDIR)\textpose.obj" : textpose_rules.h
"$(INTDIR)\pageview.obj" : panel_geometry.h
"$(INTDIR)\fonts.obj" : panel_geometry.h
"$(INTDIR)\arc.obj" "$(INTDIR)\traj.obj" : woodring_dash.h
"$(INTDIR)\protsupp.obj" : comic_wire.h
"$(INTDIR)\panel.obj" : panel_geometry.h panel_order.h
"$(INTDIR)\bodycam.obj" : panel_geometry.h bodycam.h
"$(INTDIR)\mainfrm.obj" "$(INTDIR)\chat.obj" : mainfrm.h
"$(INTDIR)\panel.obj" "$(INTDIR)\pageview.obj" "$(INTDIR)\mainfrm.obj" "$(INTDIR)\chatbars.obj" "$(INTDIR)\spltchat.obj" "$(INTDIR)\saywnd.obj" "$(INTDIR)\bodycam.obj" "$(INTDIR)\tabbar.obj" : dpiscale.h
"$(INTDIR)\bodycam.obj" : saywnd.h
"$(INTDIR)\chat.obj" : saywnd.h
"$(INTDIR)\chatdoc.obj" : saywnd.h
"$(INTDIR)\chatview.obj" : saywnd.h
"$(INTDIR)\childfrm.obj" : saywnd.h
"$(INTDIR)\histent.obj" : saywnd.h
"$(INTDIR)\memblst.obj" : saywnd.h
"$(INTDIR)\pageview.obj" : saywnd.h
"$(INTDIR)\proppage.obj" : saywnd.h
"$(INTDIR)\protsupp.obj" : saywnd.h
"$(INTDIR)\saywnd.obj" : saywnd.h
"$(INTDIR)\sounddlg.obj" : saywnd.h
"$(INTDIR)\spltchat.obj" : saywnd.h
"$(INTDIR)\textview.obj" : saywnd.h
"$(INTDIR)\whisprbx.obj" : saywnd.h
"$(INTDIR)\chatbars.obj" "$(INTDIR)\saywnd.obj" : chatbars.h uiartids.h

"$(INTDIR)\ircv3.obj" : ..\portable-client\ircv3.cpp ..\portable-client\ircv3.h
	$(CPP) $(CPP_PROJ) ..\portable-client\ircv3.cpp

"$(INTDIR)\sysinfo.obj" : ..\portable-client\sysinfo.cpp ..\portable-client\sysinfo.h
	$(CPP) $(CPP_PROJ) ..\portable-client\sysinfo.cpp

"$(INTDIR)\floodguard.obj" : ..\portable-client\floodguard.cpp ..\portable-client\floodguard.h
	$(CPP) $(CPP_PROJ) ..\portable-client\floodguard.cpp

"$(INTDIR)\scripting.obj" : ..\portable-client\scripting.cpp ..\portable-client\scripting.h ..\portable-client\msl.h ..\portable-client\script_api.h ..\portable-client\script_process.h ..\portable-client\ircv3.h
	$(CPP) $(SCRIPT_PROJ) ..\portable-client\scripting.cpp

"$(INTDIR)\msl.obj" : ..\portable-client\msl.cpp ..\portable-client\msl.h ..\portable-client\scripting.h ..\portable-client\hashing.h
	$(CPP) $(SCRIPT_PROJ) ..\portable-client\msl.cpp

"$(INTDIR)\hashing.obj" : ..\portable-client\hashing.cpp ..\portable-client\hashing.h
	$(CPP) $(SCRIPT_PROJ) ..\portable-client\hashing.cpp

"$(INTDIR)\script_process.obj" : ..\portable-client\script_process.cpp ..\portable-client\script_process.h
	$(CPP) $(SCRIPT_PROJ) ..\portable-client\script_process.cpp

"$(INTDIR)\script_api.obj" : ..\portable-client\script_api.cpp ..\portable-client\script_api.h
	$(CPP) $(SCRIPT_PROJ) ..\portable-client\script_api.cpp

"$(INTDIR)\ircsock.obj" : ..\portable-client\ircv3.h

# ---- Link ----

"$(OUTDIR)\CChat.exe" : "$(INTDIR)" chat.mak chat-dpi.manifest icchat.h $(OBJS) $(ARMORTLS_DEP)
	$(LINK32) @<<
$(LINK32_FLAGS) $(OBJS) $(ARMORTLS_INPUT) $(REVIEW_LINK)
<<

# ---- Static ArmorTLS adapter (Zig 0.17.0) ----
# Always rebuild so edits anywhere in the vendored Zig sources are picked up.
ARMORTLS : "$(OUTDIR)"
	$(PYTHON) ..\armortls\build.py --zig "$(ARMOR_ZIG)" --static --target $(ARMOR_ZIG_TARGET) --output "$(ARMORTLS_LIB)"

# ---- Resource ----
"$(INTDIR)\chat.res" : chat.rc resource.h uiart.rc2 uiartids.h res\*.bmp res\*.ico assets\remastered\*.ico assets\remastered\ui\glyphs\*.ico assets\remastered\ui\wheel\*.bmp assets\remastered\ui\illustrations\*.bmp
	$(RSC) $(RSC_PROJ) chat.rc

# ---- C++ sources (no PCH) ----
{.}.cpp{$(INTDIR)}.obj:
	$(CPP) $(CPP_PROJ) $<

# ---- C sources ----
{.}.c{$(INTDIR)}.obj:
	$(CPP) $(C_PROJ) $<
