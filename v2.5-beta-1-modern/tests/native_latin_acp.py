"""Exercise the strict non-1252 fallback without changing Windows system settings."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET


def check_utf8_process(original):
    kit = Path(os.environ["ProgramFiles(x86)"]) / "Windows Kits/10/bin"
    tools = sorted(kit.glob("*/x64/mt.exe"), reverse=True)
    if not tools:
        raise RuntimeError("Windows SDK manifest tool was unavailable")
    mt = tools[0]
    with tempfile.TemporaryDirectory(dir=original.parent) as scratch:
        target = Path(scratch) / "utf8-navigation.exe"
        manifest = target.with_suffix(".manifest")
        shutil.copyfile(original, target)
        external = Path(str(original)+".manifest")
        if external.is_file():
            shutil.copyfile(external,manifest)
        else:
            subprocess.run([mt, "-nologo", "-inputresource:"+str(target)+";#1", "-out:"+str(manifest)], check=True)
        doc = ET.parse(manifest)
        root = doc.getroot()
        asm = "urn:schemas-microsoft-com:asm.v3"
        ws = "http://schemas.microsoft.com/SMI/2019/WindowsSettings"
        app = root.find("{"+asm+"}application")
        if app is None:
            app = ET.SubElement(root,"{"+asm+"}application")
        settings = app.find("{"+asm+"}windowsSettings")
        if settings is None:
            settings = ET.SubElement(app,"{"+asm+"}windowsSettings")
        acp = settings.find("{"+ws+"}activeCodePage")
        if acp is None:
            acp = ET.SubElement(settings,"{"+ws+"}activeCodePage")
        acp.text = "UTF-8"
        doc.write(manifest, encoding="utf-8", xml_declaration=True)
        subprocess.run([mt, "-nologo", "-manifest", manifest, "-outputresource:"+str(target)+";#1"],check=True)
        env=dict(os.environ)
        env["PATH"]=str(original.parent)+os.pathsep+env["PATH"]
        subprocess.run([target,"--check-latin-acp","unused","unused"],cwd=original.parent,env=env,check=True,timeout=60)
