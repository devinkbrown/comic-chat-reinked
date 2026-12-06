project(
  'comic-chat-portable-client',
  'cpp',
  version: '3.0.0',
  meson_version: '>=1.8.0',
  default_options: ['cpp_std=c++26'],
)

# Optimized builds put each function and global in its own section so the
# linker drops and folds whatever nothing uses (pass -Db_lto=true for LTO).
if get_option('optimization') not in ['0', 'g']
  portable_cpp = meson.get_compiler('cpp')
  if portable_cpp.get_argument_syntax() == 'msvc'
    add_project_arguments('/Gy', '/Gw', '/Zc:inline', language: 'cpp')
    add_project_link_arguments('/OPT:REF', '/OPT:ICF', language: 'cpp')
  else
    add_project_arguments(portable_cpp.get_supported_arguments('-ffunction-sections', '-fdata-sections'), language: 'cpp')
    add_project_link_arguments(portable_cpp.get_supported_link_arguments(
      host_machine.system() == 'darwin' ? '-Wl,-dead_strip' : '-Wl,--gc-sections'), language: 'cpp')
  endif
endif

ircv3 = static_library(
  'comic_chat_ircv3',
  'ircv3.cpp',
  install: false,
)
ircv3_dep = declare_dependency(
  link_with: ircv3,
  include_directories: include_directories('.'),
)

python = import('python').find_installation()
woodring = static_library('comic_chat_woodring', 'woodring.cpp',
  '../windows/spline.cpp', '../windows/splinutl.cpp',
  '../windows/vector2d.cpp', cpp_args: ['-DCOMIC_CHAT_PORTABLE_SPLINE'])
woodring_test = executable('woodring_test', 'tests/woodring_test.cpp', link_with: woodring)
test('woodring', woodring_test)

# /sysinfo: system and client statistics to share in a room.
sysinfo_deps = []
if host_machine.system() == 'windows'
  foreach lib : ['iphlpapi', 'advapi32', 'user32']
    sysinfo_deps += meson.get_compiler('cpp').find_library(lib)
  endforeach
elif host_machine.system() == 'darwin'
  # The graphics processor's model, for /sysinfo.
  sysinfo_deps += dependency('appleframeworks', modules: ['IOKit', 'CoreFoundation'])
endif
sysinfo = static_library('comic_chat_sysinfo', 'sysinfo.cpp', dependencies: sysinfo_deps, install: false)
# Flood protection, linked wherever /sysinfo is: both are client commands.
flood = static_library('comic_chat_flood', 'floodguard.cpp', install: false)
flood_test = executable('floodguard_test', 'tests/floodguard_test.cpp', link_with: flood)
test('floodguard', flood_test)
# Scripting: mIRC inside the client; Python, JavaScript, Java and Rust as processes.
script = static_library('comic_chat_script', 'scripting.cpp', 'msl.cpp', 'hashing.cpp', 'script_process.cpp', 'script_api.cpp',
  dependencies: [ircv3_dep, dependency('threads')], install: false)
script_dep = declare_dependency(link_with: script, dependencies: [ircv3_dep, dependency('threads')], include_directories: include_directories('.'))
test('scripting', executable('scripting_test', 'tests/scripting_test.cpp', dependencies: script_dep), timeout: 300)
sysinfo_dep = declare_dependency(link_with: [sysinfo, flood, script], dependencies: sysinfo_deps + [dependency('threads')], include_directories: include_directories('.'))
sysinfo_test = executable('sysinfo_test', 'tests/sysinfo_test.cpp', dependencies: sysinfo_dep)
test('sysinfo', sysinfo_test)

pose_resources = custom_target('classic_pose_resources',
  input: '../windows/chat.rc',
  output: 'classic_pose_resources.inc',
  command: [python, files('scripts/emit_pose_rules.py'), '@INPUT@', '@OUTPUT@'],
)
pose_engine = static_library('comic_chat_textpose', ['classic_pose.cpp', pose_resources], install: false)
pose_test = executable('classic_pose_test', 'tests/classic_pose_test.cpp', link_with: pose_engine)
test('classic_pose', pose_test)

qt_app = get_option('qt6_app')
if not qt_app.disabled()
  qt6_widgets = dependency('qt6', modules: ['Core', 'Gui', 'Widgets', 'Network'], required: qt_app)
  if qt6_widgets.found()
    zig = find_program(get_option('armor_zig'))
    target_args = []
    if get_option('armor_target') != ''
      target_args = ['--target', get_option('armor_target')]
    elif meson.is_cross_build()
      error('Set -Darmor_target to the Zig triple for the Qt target')
    endif
    win = host_machine.system() == 'windows'
    armor = custom_target('armor_tls',
      input: '../../armortls/build.py',
      output: win ? 'comic_chat_armortls.lib' : 'libcomic_chat_armortls.a',
      depfile: 'armor-tls.d',
      command: [python, '@INPUT@', '--zig', zig.full_path(), '--static', '--depfile', '@DEPFILE@',
                '--output', '@OUTPUT@'] + target_args,
    )
    native_libs = []
    if win
      cpp = meson.get_compiler('cpp')
      foreach lib : ['crypt32', 'advapi32', 'ntdll', 'ws2_32']
        native_libs += cpp.find_library(lib)
      endforeach
    endif
    vault_defs = []
    if not win
      qt6_widgets = declare_dependency(dependencies: [qt6_widgets, dependency('threads')])
      if host_machine.system() == 'darwin'
        # macOS keeps device secrets in the Keychain.
        native_libs += dependency('appleframeworks', modules: ['Security', 'CoreFoundation'])
        vault_service = dependency('', required: false)
      else
        vault_service = dependency('libsecret-1', version: '>=0.19', required: false)
      endif
      if vault_service.found()
        native_libs += vault_service
        vault_defs = ['-DCOMIC_CHAT_HAS_LIBSECRET']
      endif
    endif
    armor_dep = declare_dependency(link_with: armor, dependencies: native_libs, compile_args: vault_defs)
    rcc = find_program('rcc6', 'rcc-qt6', 'rcc', required: false)
    if not rcc.found()
      qmake = find_program('qmake6', 'qmake-qt6', 'qmake')
      qt_libexec = run_command(qmake, '-query', 'QT_HOST_LIBEXECS', check: true).stdout().strip()
      qt_bins = run_command(qmake, '-query', 'QT_HOST_BINS', check: true).stdout().strip()
      rcc = find_program('rcc', dirs: [qt_libexec, qt_bins])
    endif
    art_bundle = custom_target('classic_art_bundle',
      input: 'scripts/build_art_resources.py',
      output: 'comic-chat-art.rcc',
      command: [python, '@INPUT@', rcc, '@OUTPUT@', '@DEPFILE@'],
      depfile: 'classic-art.d',
      build_by_default: true,
      install: true,
      install_dir: get_option('datadir') / 'comic-chat',
    )
    art_lib = static_library('comic_chat_art', 'classic_art.cpp', link_with: woodring, dependencies: qt6_widgets)
    qt_print = dependency('qt6', modules: ['PrintSupport'], required: false)
    qt_media = dependency('qt6', modules: ['Multimedia'], version: '>=6.4', required: false)
    media_args = qt_media.found() ? ['-DCOMIC_CHAT_MULTIMEDIA'] : []
    media_test = executable('onyx_media_test', 'tests/onyx_media_test.cpp', dependencies: [qt6_widgets, armor_dep])
    test('onyx_media', media_test)
    if qt_media.found()
      call_test = executable('onyx_call_test', 'tests/onyx_call_test.cpp', dependencies: [qt6_widgets, qt_media, ircv3_dep, armor_dep])
      test('onyx_call', call_test, env: ['QT_QPA_PLATFORM=offscreen'])
    endif
    print_args = qt_print.found() ? ['-DCOMIC_CHAT_PRINT_DIALOG'] : []
    app_resources = []
    if host_machine.system() == 'windows'
      app_resources = import('windows').compile_resources('comic-chat-portable.rc',
        depend_files: files('../windows/assets/remastered/comic-chat-app.ico'))
    endif
    executable(
      'comic-chat-portable',
      ['main.cpp', 'qt_dialogs.cpp', 'protected_room.cpp', 'fast_connect.cpp', 'armor_session.cpp', 'onyx_group.cpp', 'onyx_backup.cpp', 'onyx_directory.cpp', 'onyx_vault.cpp', 'onyx_members.cpp'],
      app_resources,
      dependencies: [qt6_widgets, qt_print, qt_media, ircv3_dep, armor_dep, sysinfo_dep],
      cpp_args: print_args + media_args,
      link_with: [pose_engine, art_lib],
      link_depends: art_bundle,
      install: true,
    )
    vault_test = executable('onyx_vault_test', ['tests/onyx_vault_test.cpp', 'onyx_group.cpp', 'onyx_backup.cpp', 'onyx_vault.cpp'],
      dependencies: [qt6_widgets, armor_dep], install: false)
    # Needs a usable Secret Service; CI runs it through .github/scripts/test-secret-service.sh.
    test('onyx_vault', vault_test, suite: 'keyring')
    group_test = executable('onyx_group_test', ['tests/onyx_group_test.cpp', 'onyx_group.cpp', 'onyx_backup.cpp', 'onyx_directory.cpp', 'onyx_vault.cpp', 'onyx_members.cpp'],
      dependencies: [qt6_widgets, ircv3_dep, armor_dep], install: false)
    test('onyx_group', group_test)
    art_test = executable('classic_art_test', 'tests/classic_art_test.cpp', link_with: [art_lib, pose_engine],
      dependencies: qt6_widgets, link_depends: art_bundle)
    test('classic_art', art_test, env: ['QT_QPA_PLATFORM=offscreen'])
    qt_irc_test = executable(
      'qt_irc_test',
      ['tests/qt_irc_test.cpp', 'qt_dialogs.cpp', 'protected_room.cpp', 'fast_connect.cpp', 'armor_session.cpp', 'onyx_group.cpp', 'onyx_backup.cpp', 'onyx_directory.cpp', 'onyx_vault.cpp', 'onyx_members.cpp'],
      dependencies: [qt6_widgets, qt_print, qt_media, ircv3_dep, armor_dep, sysinfo_dep],
      cpp_args: ['-DCOMIC_CHAT_GROUP_ACCEPTANCE'] + print_args + media_args,
      link_with: [pose_engine, art_lib],
      link_depends: art_bundle,
      install: false,
    )
    test('qt_irc', qt_irc_test, env: ['QT_QPA_PLATFORM=offscreen'])
    if host_machine.system() in ['linux', 'freebsd']
      install_data('../windows/assets/remastered/comic-chat-app.png', rename: 'comic-chat-portable.png',
                   install_dir: get_option('datadir') / 'pixmaps')
      install_data('../../armortls/onyx/LICENSE', rename: 'ArmorTLS-AGPL.txt',
                   install_dir: get_option('datadir') / 'licenses' / 'comic-chat-portable')
      install_data(
        'comic-chat-portable.desktop',
        install_dir: get_option('datadir') / 'applications',
      )
    endif
  endif
endif

ircv3_test = executable(
  'ircv3_test',
  'tests/ircv3_test.cpp',
  dependencies: ircv3_dep,
  install: false,
)

test('ircv3', ircv3_test)

# Against a real UnrealIRCd, Solanum or InspIRCd; .github/workflows/server-compat.yml runs it.
compat_deps = [ircv3_dep]
if host_machine.system() == 'windows'
  compat_deps += meson.get_compiler('cpp').find_library('ws2_32')
endif
server_compat_test = executable(
  'server_compat_test',
  'tests/server_compat_test.cpp',
  dependencies: compat_deps,
  install: false,
)

if host_machine.system() in ['linux', 'freebsd']
  transport = static_library('comic_chat_transport', 'posix_transport.cpp', install: false)
  transport_test = executable(
    'posix_transport_test',
    'tests/posix_transport_test.cpp',
    link_with: transport,
    include_directories: include_directories('.'),
    dependencies: dependency('threads'),
    install: false,
  )
  test('posix_transport', transport_test)
endif
