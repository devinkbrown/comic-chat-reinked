# The HTML help, generated from this folder's Markdown into Help\ beside CChat.exe.
build_help = files('../../../scripts/build-help.py')
help_pages = run_command(python, build_help, '--list', check: true).stdout().strip().split('\n')
help_sources = []
foreach page : help_pages
  if page.endswith('.html')
    help_sources += page.replace('.html', '.md')
  endif
endforeach
custom_target('help', input: files(help_sources),
  output: help_pages,
  depend_files: files('../../../scripts/help.css') + build_help,
  command: [python, build_help, '--source', meson.current_source_dir(), '--output', meson.current_build_dir()],
  build_by_default: true, install: true, install_dir: get_option('bindir') / 'Help')
