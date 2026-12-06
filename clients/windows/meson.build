project('comic-chat-mfc', 'c', 'cpp', version: '2.5.0', meson_version: '>=1.8.0',
  default_options: ['buildtype=release', 'cpp_std=vc++latest', 'b_vscrt=static_from_buildtype',
                    'b_ndebug=if-release', 'warning_level=1'])

cpp = meson.get_compiler('cpp')
if host_machine.system() != 'windows' or cpp.get_id() != 'msvc'
  error('The original MFC client requires an x86 or x64 MSVC developer prompt.')
endif
arch = host_machine.cpu_family()
if arch not in ['x86', 'x86_64']
  error('Select a Win32 or x64 MSVC target.')
endif
debug_client = get_option('buildtype') == 'debug'
if get_option('b_vscrt') not in ['static_from_buildtype', debug_client ? 'mtd' : 'mt']
  error('CChat needs static MFC and the matching static CRT (b_vscrt=static_from_buildtype).')
endif
x64 = arch == 'x86_64'
ui = get_option('onyx_ui')
if not x64 and ui != 'base'
  error('The optional Onyx UI requires the x64 ArmorTLS client.')
endif

python = import('python').find_installation()
fs = import('fs')
inputs = files('meson_inputs.py')
includes = include_directories('.', '../../original/inc')
mfc_root = run_command(python, '-c', 'import os; print(os.environ["VCToolsInstallDir"])',
  check: true).stdout().strip()
mfc_lib = mfc_root / 'ATLMFC/lib/spectre' / (x64 ? 'x64' : 'x86')
if not fs.is_dir(mfc_lib)
  error('Install the Spectre-mitigated MFC libraries for the selected architecture.')
endif
zlib = get_option('zlib_lib')
if zlib == '' and not x64
  zlib = meson.current_source_dir() / '../../original/lib/i386/zlib.lib'
endif
if not fs.is_absolute(zlib) or not fs.is_file(zlib)
  error('Pass -Dzlib_lib=<absolute path to the target architecture static zlib .lib>.')
endif

# Both native build systems compile the same source set.
sources = run_command(python, inputs, 'sources', files('chat.mak'), check: true).stdout().strip().split('\n')
midl = custom_target('automation', input: 'base/icchat.idl',
  output: ['icchat.h', 'icchat_i.c', 'icchat.tlb', 'icchat_p.c', 'dlldata.c'],
  command: [find_program('midl'), '/nologo', '/env', x64 ? 'x64' : 'win32',
            '/out', '@OUTDIR@', '/I', meson.current_source_dir() / '../../original/inc',
            '/h', 'icchat.h', '/iid', 'icchat_i.c', '/tlb', 'icchat.tlb',
            '/proxy', 'icchat_p.c', '/dlldata', 'dlldata.c', '@INPUT@'],
  install: true, install_dir: [false, false, get_option('bindir'), false, false])

defines = ['WIN32', '_WINDOWS', '_MBCS', debug_client ? '_DEBUG' : 'NDEBUG']
libs = []
link_targets = []
if x64
  defines += 'COMIC_CHAT_HAS_ARMORTLS'
  zig = find_program(get_option('armor_zig'))
  armor = custom_target('native_armortls', input: '../../armortls/build.py',
    output: 'comic_chat_armor.lib', depfile: 'native-armor.d',
    command: [python, '@INPUT@', '--zig', zig.full_path(), '--static',
              '--target', 'x86_64-windows-msvc', '--depfile', '@DEPFILE@', '--output', '@OUTPUT@'])
  link_targets += armor
  armor_system = []
  foreach name : ['crypt32', 'advapi32', 'ntdll']
    armor_system += cpp.find_library(name)
  endforeach
  libs += armor_system
endif
bridge_link = []
if ui != 'base'
  qt = dependency('qt6', modules: ['Core', 'Gui', 'Widgets', 'Network'], version: '>=6.2')
  # Room calls use the shared Qt call dialog when Qt Multimedia 6.4 or newer is installed.
  qt_media = dependency('qt6', modules: ['Multimedia'], version: '>=6.4', required: false)
  bridge_args = ['/DCC_NATIVE_REVIEW_BUILD']
  if qt_media.found()
    bridge_args += '/DCOMIC_CHAT_MULTIMEDIA'
  endif
  bridge = shared_library('classic_onyx_review',
    'onyx_native/review_bridge.cpp', 'onyx_native/group_workspace.cpp',
    '../portable/ircv3.cpp', '../portable/protected_room.cpp',
    '../portable/armor_session.cpp', '../portable/onyx_group.cpp',
    '../portable/onyx_backup.cpp', '../portable/onyx_members.cpp',
    '../portable/onyx_vault.cpp', '../portable/onyx_directory.cpp',
    cpp_args: bridge_args, dependencies: [qt, qt_media] + armor_system,
    link_with: armor, override_options: ['b_vscrt=from_buildtype'], install: true)
  link_targets += bridge
  # Delay-loaded, so the client starts (without Onyx review) when the DLL or Qt is missing.
  libs += cpp.find_library('delayimp')
  bridge_link = ['/DELAYLOAD:classic_onyx_review.dll']
  defines += 'COMIC_CHAT_NATIVE_DEVICE_REVIEW'
  if ui == 'protected'
    defines += 'COMIC_CHAT_NATIVE_GROUP_ACCEPTANCE'
  endif
endif

flags = []
foreach define : defines
  flags += '/D' + define
endforeach
rc_assets = run_command(python, inputs, 'resources', files('chat.rc', 'uiart.rc2'),
  check: true).stdout().strip().split('\n')
resources = import('windows').compile_resources('chat.rc', args: ['/l', '0x409'] + flags,
  include_directories: includes,
  depend_files: files('resource.h', 'uiartids.h', 'uiart.rc2', 'res/chat.rc2', 'cchat.rcv') + files(rc_assets))
foreach name : ['uuid', 'secur32', 'comctl32', 'ole32', 'oleaut32', 'oldnames',
                'wsock32', 'shell32', 'winmm', 'imm32', 'winspool', 'comdlg32', 'oledlg', 'wininet', 'iphlpapi']
  libs += cpp.find_library(name)
endforeach
manifest = files('chat-dpi.manifest')
cpp_flags = flags + ['/Zc:forScope-', '/Zc:strictStrings-']
# Scripting, shared with the portable clients, keeps standard C++ rules.
scripting = static_library('comic_mfc_script',
  run_command(python, inputs, 'scripting', files('chat.mak'), check: true).stdout().strip().split('\n'),
  cpp_args: flags + ['/EHsc'])
link_targets += scripting
native_deps = declare_dependency(include_directories: includes, dependencies: libs, link_with: link_targets,
  link_args: ['/FORCE:MULTIPLE', '/NODEFAULTLIB:libc', '/LIBPATH:' + mfc_lib, zlib] + bridge_link)
app = executable('CChat', sources, midl[0], midl[1], resources, dependencies: native_deps,
  c_args: flags, cpp_args: cpp_flags, link_depends: manifest + files(zlib),
  link_args: ['/MANIFEST:EMBED', '/MANIFESTINPUT:' + manifest[0].full_path()], win_subsystem: 'windows', install: true)
foreach name : ['irc-send-queue', 'dcc-loopback']
  check = executable(name, 'tests/' + name + '.cpp', midl[0], objects: app.extract_all_objects(recursive: false),
    dependencies: native_deps, cpp_args: cpp_flags, link_depends: files(zlib), build_by_default: false)
  test(name, check, timeout: 120)
endforeach
if x64
  tls_check = executable('irc-armor', 'tests/irc-armor.cpp', midl[0],
    objects: app.extract_all_objects(recursive: false), dependencies: native_deps,
    cpp_args: cpp_flags + ['/DCOMIC_CHAT_FULL_CLIENT_TEST'], link_depends: files(zlib), build_by_default: false)
  test('irc-armor', python, args: [files('tests/irc-armor.py'), tls_check, '--room-policy', '--native-client', app],
    timeout: 240)
endif
daemon = get_option('onyx_server')
if daemon != ''
  if not x64 or not fs.is_absolute(daemon) or not fs.is_file(daemon)
    error('Live Onyx tests need an x64 build and an absolute path to the daemon.')
  endif
  test('onyx-account', python, args: [files('tests/live-onyx-account.py'), daemon, tls_check, app], timeout: 180)
  if ui != 'base'
    widgets = shared_library('classic_review_widget_test', 'tests/native-review-widgets.cpp', 'tests/group-test-widgets.cpp',
      dependencies: qt, override_options: ['b_vscrt=from_buildtype'], build_by_default: false)
    review_check = executable('native-review', 'tests/native-review.cpp', midl[0],
      objects: app.extract_all_objects(recursive: false), dependencies: native_deps, cpp_args: cpp_flags,
      link_with: widgets, link_depends: files(zlib), build_by_default: false)
    test('onyx-device', python, args: [files('tests/live-onyx-account.py'), daemon, review_check],
      timeout: 180, is_parallel: false)
  endif
  if ui == 'protected'
    group_check = executable('native-group', 'tests/native-group.cpp', midl[0], objects: app.extract_all_objects(recursive: false),
      dependencies: native_deps, cpp_args: cpp_flags, link_with: widgets, link_depends: files(zlib), build_by_default: false)
    test('onyx-group', python, args: [files('tests/live-native-group.py'), daemon, group_check], timeout: 480, is_parallel: false)
    if qt_media.found()
      test('onyx-call', python, args: [files('tests/live-native-group.py'), daemon, group_check, '--native-call',
        '--native-call-only'], timeout: 240, is_parallel: false)
    endif
  endif
endif
install_data('cchat.hlp', install_dir: get_option('bindir'))
install_subdir('comicart', install_dir: get_option('bindir') / 'ComicArt', strip_directory: true)
install_subdir('artpack1', install_dir: get_option('bindir') / 'ArtPack1',
  strip_directory: true, exclude_directories: ['archive'])
license_dir = get_option('datadir') / 'licenses/comic-chat-mfc'
install_data('../../LICENSE', install_dir: license_dir)
if x64
  install_data('../../armortls/onyx/LICENSE', install_dir: license_dir, rename: 'Onyx-LICENSE.txt')
endif
