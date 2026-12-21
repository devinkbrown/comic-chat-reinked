cmake_minimum_required(VERSION 3.25)
project(comic_chat_portable_core LANGUAGES CXX)

# CMake has no C++26 flag for MSVC; its C++23 setting is /std:c++latest, the
# same standard the Windows client's Meson build uses (vc++latest).
if(MSVC)
    set(CMAKE_CXX_STANDARD 23)
else()
    set(CMAKE_CXX_STANDARD 26)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Release builds optimize across files (LTO) where the toolchain can.
option(COMIC_CHAT_LTO "Link-time optimization for release builds" ON)
if(COMIC_CHAT_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT comic_chat_ipo OUTPUT comic_chat_ipo_error LANGUAGES CXX)
    if(comic_chat_ipo)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL ON)
    else()
        message(STATUS "No link-time optimization: ${comic_chat_ipo_error}")
    endif()
endif()

# Optimized builds put each function and global in its own section so the
# linker drops and folds whatever nothing uses.
set(comic_chat_optimized "$<NOT:$<CONFIG:Debug>>")
if(MSVC)
    add_compile_options("$<${comic_chat_optimized}:/Gy;/Gw;/Zc:inline>")
    add_link_options("$<${comic_chat_optimized}:/OPT:REF;/OPT:ICF>")
else()
    add_compile_options("$<${comic_chat_optimized}:-ffunction-sections;-fdata-sections>")
    if(APPLE)
        add_link_options("$<${comic_chat_optimized}:LINKER:-dead_strip>")
    else()
        add_link_options("$<${comic_chat_optimized}:LINKER:--gc-sections>")
    endif()
endif()

add_library(comic_chat_ircv3 ircv3.cpp)
target_include_directories(comic_chat_ircv3 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# /sysinfo: system and client statistics to share in a room.
add_library(comic_chat_sysinfo STATIC sysinfo.cpp)
target_include_directories(comic_chat_sysinfo PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
    target_link_libraries(comic_chat_sysinfo PUBLIC iphlpapi advapi32 user32)
elseif(APPLE)
    # The graphics processor's model, for /sysinfo.
    target_link_libraries(comic_chat_sysinfo PUBLIC "-framework IOKit" "-framework CoreFoundation")
endif()
# Flood protection, linked wherever /sysinfo is: both are client commands.
add_library(comic_chat_flood STATIC floodguard.cpp)
target_include_directories(comic_chat_flood PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comic_chat_sysinfo PUBLIC comic_chat_flood)

# Scripting: mIRC scripts run inside the client; Python, JavaScript, Java and
# Rust scripts run as their own processes.
find_package(Threads REQUIRED)
add_library(comic_chat_script STATIC scripting.cpp msl.cpp hashing.cpp script_process.cpp script_api.cpp
    script_sockets.cpp script_native.cpp)
target_include_directories(comic_chat_script PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(comic_chat_script PUBLIC comic_chat_ircv3 Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(comic_chat_script PUBLIC ws2_32)
endif()
# Linked wherever /sysinfo is: every client.
target_link_libraries(comic_chat_sysinfo PUBLIC comic_chat_script)

add_library(comic_chat_woodring STATIC woodring.cpp
    ../windows/spline.cpp ../windows/splinutl.cpp ../windows/vector2d.cpp)
target_compile_definitions(comic_chat_woodring PRIVATE COMIC_CHAT_PORTABLE_SPLINE)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    set(pose_rules "${CMAKE_CURRENT_BINARY_DIR}/classic_pose_resources.inc")
    add_custom_command(OUTPUT "${pose_rules}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/emit_pose_rules.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../windows/chat.rc" "${pose_rules}"
        DEPENDS scripts/emit_pose_rules.py ../windows/chat.rc
        VERBATIM)
    add_library(comic_chat_textpose STATIC classic_pose.cpp "${pose_rules}")
    target_include_directories(comic_chat_textpose PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
endif()

option(COMIC_CHAT_BUILD_QT_APP "Build the optional Qt 6 Widgets preview" ON)
if(COMIC_CHAT_BUILD_QT_APP)
    find_package(Qt6 6.2 COMPONENTS Widgets Network QUIET)
    if(Qt6Widgets_FOUND AND Qt6Network_FOUND)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        find_program(ARMOR_ZIG NAMES zig REQUIRED)
        set(ARMOR_TARGET "" CACHE STRING "Zig target triple for cross-compiling ArmorTLS")
        set(armor_target_args)
        if(ARMOR_TARGET)
            list(APPEND armor_target_args --target ${ARMOR_TARGET})
        elseif(CMAKE_CROSSCOMPILING)
            message(FATAL_ERROR "Set ARMOR_TARGET to the Zig triple for the Qt target")
        endif()
        set(armor_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../armortls")
        set(armor_lib "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_STATIC_LIBRARY_PREFIX}comic_chat_armortls${CMAKE_STATIC_LIBRARY_SUFFIX}")
        file(GLOB_RECURSE armor_sources CONFIGURE_DEPENDS "${armor_dir}/*.zig")
        add_custom_command(OUTPUT "${armor_lib}"
            COMMAND "${Python3_EXECUTABLE}" "${armor_dir}/build.py" --zig "${ARMOR_ZIG}" --static
                    --output "${armor_lib}" ${armor_target_args}
            DEPENDS "${armor_dir}/build.py" ${armor_sources}
            VERBATIM)
        add_custom_target(build_armor_tls DEPENDS "${armor_lib}")
        add_library(comic_chat_armor STATIC armor_session.cpp onyx_group.cpp onyx_directory.cpp onyx_vault.cpp onyx_members.cpp onyx_backup.cpp)
        add_dependencies(comic_chat_armor build_armor_tls)
        if(APPLE)
            # Device secrets live in the login keychain.
            target_link_libraries(comic_chat_armor PRIVATE "-framework Security" "-framework CoreFoundation")
        elseif(UNIX)
            find_package(PkgConfig QUIET)
            if(PkgConfig_FOUND)
                pkg_check_modules(SECRET_SERVICE QUIET IMPORTED_TARGET "libsecret-1>=0.19")
                if(TARGET PkgConfig::SECRET_SERVICE)
                    target_compile_definitions(comic_chat_armor PRIVATE COMIC_CHAT_HAS_LIBSECRET)
                    target_link_libraries(comic_chat_armor PRIVATE PkgConfig::SECRET_SERVICE)
                endif()
            endif()
        endif()
        target_link_libraries(comic_chat_armor PUBLIC Qt6::Network "${armor_lib}")
        if(WIN32)
            target_link_libraries(comic_chat_armor PUBLIC crypt32 advapi32 ntdll ws2_32)
            if(CMAKE_SIZEOF_VOID_P EQUAL 8)
                add_library(classic_onyx_review SHARED EXCLUDE_FROM_ALL
                    ../windows/onyx_native/review_bridge.cpp
                    ../windows/onyx_native/group_workspace.cpp protected_room.cpp)
                target_compile_definitions(classic_onyx_review PRIVATE CC_NATIVE_REVIEW_BUILD)
                target_link_libraries(classic_onyx_review PRIVATE comic_chat_armor comic_chat_ircv3 Qt6::Widgets)
                option(COMIC_CHAT_NATIVE_PAIR_VIEW "Build the gated two-speaker private view into the original client's bridge" OFF)
                if(COMIC_CHAT_NATIVE_PAIR_VIEW)
                    target_compile_definitions(classic_onyx_review PRIVATE COMIC_CHAT_NATIVE_PAIR_VIEW)
                endif()
                if(BUILD_TESTING)
                    add_library(classic_review_widget_test SHARED EXCLUDE_FROM_ALL
                        ../windows/tests/native-review-widgets.cpp
                        ../windows/tests/group-test-widgets.cpp)
                    target_link_libraries(classic_review_widget_test PRIVATE Qt6::Widgets)
                    option(COMIC_CHAT_TEST_NATIVE_PAIR_BINDING "Build the isolated private pair binding fixture" OFF)
                    if(COMIC_CHAT_TEST_NATIVE_PAIR_BINDING)
                        target_compile_definitions(classic_onyx_review PRIVATE COMIC_CHAT_NATIVE_PAIR_BINDING)
                        target_compile_definitions(classic_review_widget_test PRIVATE COMIC_CHAT_NATIVE_PAIR_BINDING)
                    endif()
                endif()
            endif()
        endif()
        set(art_dir "${CMAKE_CURRENT_SOURCE_DIR}/../windows/comicart")
        file(GLOB art_packs CONFIGURE_DEPENDS "${art_dir}/*.avb" "${art_dir}/*.bgb"
             "${art_dir}/../artpack1/*.avb" "${art_dir}/../artpack1/*.bgb"
             "${art_dir}/../assets/remastered/ui/glyphs/*.png" "${art_dir}/../assets/remastered/ui/icons/*.png"
             "${art_dir}/../assets/remastered/ui/illustrations/butterfly.png")
        set(app_art "${art_dir}/../assets/remastered/comic-chat-app")
        set(art_bundle "${CMAKE_CURRENT_BINARY_DIR}/comic-chat-art.rcc")
        add_executable(encode_jpeg scripts/encode_jpeg.cpp)
        target_link_libraries(encode_jpeg PRIVATE Qt6::Gui)
        add_custom_command(OUTPUT "${art_bundle}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_art_resources.py"
                    "$<TARGET_FILE:Qt6::rcc>" "$<TARGET_FILE:encode_jpeg>" "${art_bundle}"
            DEPENDS encode_jpeg scripts/build_art_resources.py ../../scripts/extract-comic-art.py ../../scripts/inventory-comic-art.py ../windows/chat.rc "${app_art}.png" ${art_packs}
            VERBATIM)
        add_custom_target(build_classic_art DEPENDS "${art_bundle}")
        # art_import.cpp reads users' own .avb and .bgb files at run time; ArmorTLS
        # inflates their zlib planes (armortls/inflate.zig), so no separate zlib.
        # The 8x paintings are JPEGs losslessly recompressed as JPEG XL; libjxl
        # rebuilds the original JPEG (jxl_jpeg.cpp). pkg-config finds libjxl,
        # or on Windows JXL_ROOT names an unpacked libjxl release.
        set(JXL_ROOT "" CACHE PATH "Unpacked libjxl release (include, lib, bin) when pkg-config cannot find libjxl")
        if(JXL_ROOT)
            add_library(comic_chat_jxl SHARED IMPORTED)
            set_target_properties(comic_chat_jxl PROPERTIES
                IMPORTED_IMPLIB "${JXL_ROOT}/lib/jxl.lib" IMPORTED_LOCATION "${JXL_ROOT}/bin/jxl.dll"
                INTERFACE_INCLUDE_DIRECTORIES "${JXL_ROOT}/include")
            # The app and tests run from the build directory.
            file(GLOB jxl_runtime "${JXL_ROOT}/bin/jxl.dll" "${JXL_ROOT}/bin/jxl_cms.dll" "${JXL_ROOT}/bin/brotli*.dll")
            file(COPY ${jxl_runtime} DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")
        else()
            find_package(PkgConfig REQUIRED)
            pkg_check_modules(JXL REQUIRED IMPORTED_TARGET libjxl)
            add_library(comic_chat_jxl ALIAS PkgConfig::JXL)
        endif()
        add_library(comic_chat_art STATIC classic_art.cpp art_import.cpp jxl_jpeg.cpp)
        target_link_libraries(comic_chat_art PUBLIC comic_chat_woodring comic_chat_armor Threads::Threads)
        target_link_libraries(comic_chat_art PRIVATE comic_chat_jxl)
        add_dependencies(comic_chat_art build_classic_art)
        target_link_libraries(comic_chat_art PUBLIC comic_chat_textpose Qt6::Gui)
        add_executable(comic-chat-portable main.cpp qt_dialogs.cpp protected_room.cpp fast_connect.cpp)
        if(WIN32)
            enable_language(RC)
            target_sources(comic-chat-portable PRIVATE comic-chat-portable.rc)
            set_property(SOURCE comic-chat-portable.rc APPEND PROPERTY OBJECT_DEPENDS "${app_art}.ico")
        endif()
        find_package(Qt6Multimedia 6.4 QUIET)
        if(TARGET Qt6::Multimedia)
            add_library(comic_chat_media INTERFACE)
            target_link_libraries(comic_chat_media INTERFACE Qt6::Multimedia)
            target_compile_definitions(comic_chat_media INTERFACE COMIC_CHAT_MULTIMEDIA)
            target_link_libraries(comic-chat-portable PRIVATE comic_chat_media)
            if(TARGET classic_onyx_review)
                # The original Windows client opens room calls through its bridge.
                target_link_libraries(classic_onyx_review PRIVATE comic_chat_media)
            endif()
        endif()
        find_package(Qt6PrintSupport QUIET)
        if(TARGET Qt6::PrintSupport)
            target_link_libraries(comic-chat-portable PRIVATE Qt6::PrintSupport)
            target_compile_definitions(comic-chat-portable PRIVATE COMIC_CHAT_PRINT_DIALOG)
        endif()
        target_link_libraries(comic-chat-portable PRIVATE comic_chat_art comic_chat_ircv3 comic_chat_armor comic_chat_sysinfo Qt6::Widgets Qt6::Network)
        set_target_properties(comic-chat-portable PROPERTIES OUTPUT_NAME comic-chat-portable)
        if(APPLE)
            # A regular Mac app: "Comic Chat.app" with its icon, and the
            # artwork in Contents/Resources where classic_art.cpp looks.
            set(app_icns "${CMAKE_CURRENT_BINARY_DIR}/comic-chat.icns")
            add_custom_command(OUTPUT "${app_icns}"
                COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/macos/make-icns.sh" "${app_art}.png" "${app_icns}"
                DEPENDS macos/make-icns.sh "${app_art}.png"
                VERBATIM)
            target_sources(comic-chat-portable PRIVATE "${app_icns}" "${art_bundle}")
            set_source_files_properties("${app_icns}" "${art_bundle}" PROPERTIES
                MACOSX_PACKAGE_LOCATION Resources GENERATED TRUE)
            set_target_properties(comic-chat-portable PROPERTIES
                OUTPUT_NAME "Comic Chat Qt"
                MACOSX_BUNDLE TRUE
                MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist.in"
                MACOSX_BUNDLE_GUI_IDENTIFIER io.github.comic-chat.portable
                MACOSX_BUNDLE_ICON_FILE comic-chat.icns
                MACOSX_BUNDLE_SHORT_VERSION_STRING 3.0.0
                MACOSX_BUNDLE_BUNDLE_VERSION 3.0.0)
            install(TARGETS comic-chat-portable BUNDLE DESTINATION .)
        endif()

        # The native interfaces share one IRC session and the comic engine,
        # which renders off screen with the same art and rules as the Qt client.
        add_library(comic_native_session STATIC native/irc_session.cpp)
        target_link_libraries(comic_native_session PUBLIC comic_chat_ircv3 comic_chat_sysinfo "${armor_lib}")
        add_dependencies(comic_native_session build_armor_tls)
        if(WIN32)
            target_link_libraries(comic_native_session PUBLIC crypt32 advapi32 ntdll)
        elseif(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
            target_link_libraries(comic_native_session PUBLIC c)
        endif()
        add_library(comic_native_engine STATIC native/comic_engine.cpp)
        target_link_libraries(comic_native_engine PUBLIC comic_chat_art comic_chat_ircv3 Qt6::Widgets)
        # Room calls run the Qt client's call engine; without Qt Multimedia the
        # apps are built without them.
        add_library(comic_native_call STATIC native/room_call.cpp)
        target_link_libraries(comic_native_call PUBLIC comic_native_engine comic_chat_ircv3)
        if(TARGET comic_chat_media)
            target_link_libraries(comic_native_call PRIVATE comic_chat_media Qt6::Network)
            target_compile_definitions(comic_native_call PRIVATE COMIC_CHAT_NATIVE_CALLS)
        endif()
        # Protected Onyx rooms: the Qt client's protected room and device
        # review, off screen, behind the apps' own windows.
        add_library(comic_native_protected STATIC native/protected_bridge.cpp protected_room.cpp)
        target_link_libraries(comic_native_protected PUBLIC comic_chat_armor comic_chat_ircv3 Qt6::Widgets)

        # GTK 4 interface for Linux and FreeBSD desktops.
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND AND NOT APPLE AND NOT WIN32)
            pkg_check_modules(GTK4 QUIET IMPORTED_TARGET gtk4>=4.10)
        endif()
        if(TARGET PkgConfig::GTK4)
            add_executable(comic-chat-gtk native/gtk/main.cpp)
            target_link_libraries(comic-chat-gtk PRIVATE comic_native_engine comic_native_session comic_native_call
                                  comic_native_protected PkgConfig::GTK4)
            add_dependencies(comic-chat-gtk build_classic_art)
            include(GNUInstallDirs)
            install(TARGETS comic-chat-gtk RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
            install(FILES "${app_art}.png" DESTINATION ${CMAKE_INSTALL_DATADIR}/pixmaps RENAME comic-chat-gtk.png)
            install(FILES native/gtk/comic-chat-gtk.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
        endif()

        # Native macOS interface (AppKit and Network.framework): "Comic Chat.app".
        if(APPLE)
            enable_language(OBJCXX)
            add_executable(comic-chat-mac MACOSX_BUNDLE native/macos/main.mm "${app_icns}" "${art_bundle}")
            set_source_files_properties(native/macos/main.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
            target_link_libraries(comic-chat-mac PRIVATE comic_native_engine comic_native_session comic_native_call comic_native_protected
                "-framework Cocoa" "-framework Network" "-framework Security" "-framework UniformTypeIdentifiers")
            set_target_properties(comic-chat-mac PROPERTIES
                OUTPUT_NAME "Comic Chat"
                # The macOS SDK headers use enum arithmetic that C++26 rejects.
                CXX_STANDARD 23
                OBJCXX_STANDARD 23
                MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist.in"
                MACOSX_BUNDLE_GUI_IDENTIFIER io.github.comic-chat.mac
                MACOSX_BUNDLE_ICON_FILE comic-chat.icns
                MACOSX_BUNDLE_SHORT_VERSION_STRING 3.0.0
                MACOSX_BUNDLE_BUNDLE_VERSION 3.0.0)
            install(TARGETS comic-chat-mac BUNDLE DESTINATION .)
        endif()

        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
            include(GNUInstallDirs)
            install(TARGETS comic-chat-portable RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
            install(FILES "${armor_dir}/onyx/LICENSE"
                    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/comic-chat-portable RENAME ArmorTLS-AGPL.txt)
            install(FILES "${art_bundle}" DESTINATION ${CMAKE_INSTALL_DATADIR}/comic-chat)
            install(FILES "${app_art}.png" DESTINATION ${CMAKE_INSTALL_DATADIR}/pixmaps RENAME comic-chat-portable.png)
            install(FILES comic-chat-portable.desktop
                    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
        endif()
    else()
        message(STATUS "Qt 6 Widgets and Network not found; skipping optional comic-chat-portable preview")
    endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
    add_library(comic_chat_transport posix_transport.cpp)
    target_include_directories(comic_chat_transport PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(ircv3_test tests/ircv3_test.cpp)
    target_link_libraries(ircv3_test PRIVATE comic_chat_ircv3)
    add_test(NAME ircv3 COMMAND ircv3_test)
    # Receive-path throughput, run by hand: not part of ctest.
    add_executable(io_bench EXCLUDE_FROM_ALL tests/io_bench.cpp)
    target_link_libraries(io_bench PRIVATE comic_chat_ircv3)
    # Against a real UnrealIRCd, Solanum or InspIRCd; .github/workflows/server-compat.yml runs it.
    add_executable(server_compat_test tests/server_compat_test.cpp)
    target_link_libraries(server_compat_test PRIVATE comic_chat_ircv3)
    if(WIN32)
        target_link_libraries(server_compat_test PRIVATE ws2_32)
    endif()
    add_executable(woodring_test tests/woodring_test.cpp)
    target_link_libraries(woodring_test PRIVATE comic_chat_woodring)
    add_test(NAME woodring COMMAND woodring_test)
    add_executable(sysinfo_test tests/sysinfo_test.cpp)
    target_link_libraries(sysinfo_test PRIVATE comic_chat_sysinfo)
    add_test(NAME sysinfo COMMAND sysinfo_test)
    add_executable(floodguard_test tests/floodguard_test.cpp)
    target_link_libraries(floodguard_test PRIVATE comic_chat_flood)
    add_test(NAME floodguard COMMAND floodguard_test)
    add_executable(scripting_test tests/scripting_test.cpp)
    target_link_libraries(scripting_test PRIVATE comic_chat_script)
    add_test(NAME scripting COMMAND scripting_test)
    if(TARGET comic_chat_textpose)
        add_executable(classic_pose_test tests/classic_pose_test.cpp)
        target_link_libraries(classic_pose_test PRIVATE comic_chat_textpose)
        add_test(NAME classic_pose COMMAND classic_pose_test)
    endif()
    if(TARGET comic-chat-portable)
        add_executable(onyx_vault_test tests/onyx_vault_test.cpp)
        target_link_libraries(onyx_vault_test PRIVATE comic_chat_armor)
        add_test(NAME onyx_vault COMMAND onyx_vault_test)
        set_tests_properties(onyx_vault PROPERTIES SKIP_RETURN_CODE 77)
        add_executable(onyx_group_test tests/onyx_group_test.cpp)
        target_link_libraries(onyx_group_test PRIVATE comic_chat_armor comic_chat_ircv3)
        add_test(NAME onyx_group COMMAND onyx_group_test)
        add_executable(classic_art_test tests/classic_art_test.cpp)
        target_link_libraries(classic_art_test PRIVATE comic_chat_art Qt6::Widgets)
        add_test(NAME classic_art COMMAND classic_art_test)
        set_tests_properties(classic_art PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        add_test(NAME classic_art_hidpi COMMAND classic_art_test)
        set_tests_properties(classic_art_hidpi PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=2")
        # 4K comic page render benchmark, run by hand: not part of ctest.
        add_executable(comic_bench tests/comic_bench.cpp)
        target_link_libraries(comic_bench PRIVATE comic_chat_art Qt6::Widgets)
        add_executable(art_import_test tests/art_import_test.cpp)
        target_link_libraries(art_import_test PRIVATE comic_chat_art Qt6::Widgets)
        target_compile_definitions(art_import_test PRIVATE "COMIC_CHAT_SOURCE=\"${CMAKE_CURRENT_SOURCE_DIR}/../..\"")
        add_test(NAME art_import COMMAND art_import_test)
        set_tests_properties(art_import PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        add_executable(native_core_test tests/native_core_test.cpp)
        target_link_libraries(native_core_test PRIVATE comic_native_engine comic_native_session comic_native_call
                              comic_native_protected)
        add_test(NAME native_core COMMAND native_core_test)
        set_tests_properties(native_core PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # The native session over real TLS against Qt's TLS server.
        add_executable(native_tls_test tests/native_tls_test.cpp)
        target_link_libraries(native_tls_test PRIVATE comic_native_session Qt6::Network)
        add_test(NAME native_tls COMMAND native_tls_test)
        add_executable(qt_irc_test tests/qt_irc_test.cpp qt_dialogs.cpp protected_room.cpp fast_connect.cpp)
        target_compile_definitions(qt_irc_test PRIVATE COMIC_CHAT_GROUP_ACCEPTANCE)
        if(TARGET comic_chat_media)
            target_link_libraries(qt_irc_test PRIVATE comic_chat_media)
            add_executable(onyx_call_test tests/onyx_call_test.cpp)
            target_link_libraries(onyx_call_test PRIVATE comic_chat_media comic_chat_armor comic_chat_ircv3 Qt6::Widgets)
            add_test(NAME onyx_call COMMAND onyx_call_test)
            set_tests_properties(onyx_call PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        endif()
        add_executable(onyx_media_test tests/onyx_media_test.cpp)
        target_link_libraries(onyx_media_test PRIVATE Qt6::Gui comic_chat_armor)
        add_test(NAME onyx_media COMMAND onyx_media_test)
        if(TARGET Qt6::PrintSupport)
            target_link_libraries(qt_irc_test PRIVATE Qt6::PrintSupport)
            target_compile_definitions(qt_irc_test PRIVATE COMIC_CHAT_PRINT_DIALOG)
        endif()
        target_link_libraries(qt_irc_test PRIVATE comic_chat_art comic_chat_ircv3 comic_chat_armor comic_chat_sysinfo Qt6::Widgets Qt6::Network)
        add_test(NAME qt_irc COMMAND qt_irc_test)
        set_tests_properties(qt_irc PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
    if(TARGET comic_chat_transport)
        find_package(Threads REQUIRED)
        add_executable(posix_transport_test tests/posix_transport_test.cpp)
        target_link_libraries(posix_transport_test PRIVATE comic_chat_transport Threads::Threads)
        add_test(NAME posix_transport COMMAND posix_transport_test)
    endif()
endif()

# On Windows a test finds Qt's DLLs through PATH. Put this build's Qt first,
# so another program's Qt on PATH (with mismatched plugins) cannot load
# instead and stop the test on an error box.
if(WIN32 AND TARGET Qt6::Core)
    get_target_property(comic_qt_core Qt6::Core IMPORTED_LOCATION_RELEASE)
    if(NOT comic_qt_core)
        get_target_property(comic_qt_core Qt6::Core IMPORTED_LOCATION)
    endif()
    get_property(comic_tests DIRECTORY PROPERTY TESTS)
    if(comic_qt_core AND comic_tests)
        get_filename_component(comic_qt_bin "${comic_qt_core}" DIRECTORY)
        set_property(TEST ${comic_tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${comic_qt_bin}")
    endif()
endif()
