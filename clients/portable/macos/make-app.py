#!/usr/bin/env python3
"""Assemble a macOS application bundle for the Meson build."""
import pathlib
import shutil
import sys

app, name, identifier, version, template, executable, icon, art = sys.argv[1:]
bundle = pathlib.Path(app)
shutil.rmtree(bundle, ignore_errors=True)
macos = bundle / "Contents" / "MacOS"
resources = bundle / "Contents" / "Resources"
macos.mkdir(parents=True)
resources.mkdir()
shutil.copy2(executable, macos / name)
shutil.copy2(icon, resources)
shutil.copy2(art, resources)

plist = pathlib.Path(template).read_text(encoding="utf-8")
for key, value in {
    "MACOSX_BUNDLE_EXECUTABLE_NAME": name,
    "MACOSX_BUNDLE_ICON_FILE": pathlib.Path(icon).name,
    "MACOSX_BUNDLE_GUI_IDENTIFIER": identifier,
    "MACOSX_BUNDLE_SHORT_VERSION_STRING": version,
    "MACOSX_BUNDLE_BUNDLE_VERSION": version,
}.items():
    plist = plist.replace("${" + key + "}", value)
(bundle / "Contents" / "Info.plist").write_text(plist, encoding="utf-8")
