"""Check the extracted x64 original client, menus and bridge on a private desktop."""
import ctypes as C
from ctypes import wintypes as W
import os
from pathlib import Path
import subprocess
import sys
import time
import uuid


class Startup(C.Structure):
    _fields_ = ([("cb", W.DWORD)] + [(n, W.LPWSTR) for n in ("reserved", "desktop", "title")]
                + [(n, W.DWORD) for n in ("x","y","width","height","cw","ch","fill","flags")]
                + [("show",W.WORD),("cbReserved",W.WORD),("reserved2",C.c_void_p)]
                + [(n,W.HANDLE) for n in ("stdin","stdout","stderr")])


class Process(C.Structure):
    _fields_ = [("handle",W.HANDLE),("thread",W.HANDLE),("pid",W.DWORD),("tid",W.DWORD)]


def bind(lib, name, result, *args):
    fn = getattr(lib, name)
    fn.argtypes, fn.restype = args, result
    return fn


user = C.WinDLL("user32",use_last_error=True)
kernel = C.WinDLL("kernel32",use_last_error=True)
enum_callback = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
create_desktop = bind(user,"CreateDesktopW",W.HANDLE,W.LPCWSTR,W.LPCWSTR,C.c_void_p,W.DWORD,W.DWORD,C.c_void_p)
close_desktop = bind(user,"CloseDesktop",W.BOOL,W.HANDLE)
windows = bind(user,"EnumDesktopWindows",W.BOOL,W.HANDLE,enum_callback,W.LPARAM)
children = bind(user,"EnumChildWindows",W.BOOL,W.HWND,enum_callback,W.LPARAM)
pid_for = bind(user,"GetWindowThreadProcessId",W.DWORD,W.HWND,C.POINTER(W.DWORD))
get_menu = bind(user,"GetMenu",W.HMENU,W.HWND)
sub_menu = bind(user,"GetSubMenu",W.HMENU,W.HMENU,C.c_int)
menu_size = bind(user,"GetMenuItemCount",C.c_int,W.HMENU)
item_id = bind(user,"GetMenuItemID",W.UINT,W.HMENU,C.c_int)
get_title = bind(user,"GetWindowTextW",C.c_int,W.HWND,W.LPWSTR,C.c_int)
post = bind(user,"PostMessageW",W.BOOL,W.HWND,W.UINT,W.WPARAM,W.LPARAM)
create = bind(kernel,"CreateProcessW",W.BOOL,W.LPCWSTR,W.LPWSTR,C.c_void_p,C.c_void_p,W.BOOL,W.DWORD,C.c_void_p,W.LPCWSTR,C.POINTER(Startup),C.POINTER(Process))
wait = bind(kernel,"WaitForSingleObject",W.DWORD,W.HANDLE,W.DWORD)
close = bind(kernel,"CloseHandle",W.BOOL,W.HANDLE)
terminate = bind(kernel,"TerminateProcess",W.BOOL,W.HANDLE,W.UINT)
modules = bind(kernel,"K32EnumProcessModules",W.BOOL,W.HANDLE,C.POINTER(W.HMODULE),W.DWORD,C.POINTER(W.DWORD))
module_name = bind(kernel,"K32GetModuleFileNameExW",W.DWORD,W.HANDLE,W.HMODULE,W.LPWSTR,W.DWORD)


def command_ids(menu):
    for i in range(menu_size(menu)):
        child = sub_menu(menu,i)
        if child:
            yield from command_ids(child)
        else:
            yield item_id(menu,i)


def run(package, document):
    package, document = Path(package).resolve(), Path(document).resolve(strict=True)
    exe = (package/"CChat.exe").resolve(strict=True)
    os.environ["PATH"] = str(Path(os.environ["SystemRoot"])/"System32")
    for key in tuple(os.environ):
        if key.startswith(("QT_", "QML", "COMIC_CHAT_")):
            del os.environ[key]
    name = "CChatPackage" + uuid.uuid4().hex
    desk = create_desktop(name,None,None,0,0x1ff,None)
    if not desk:
        raise C.WinError(C.get_last_error())
    startup, process = Startup(), Process()
    startup.cb, startup.desktop = C.sizeof(startup), name
    cmd = C.create_unicode_buffer(subprocess.list2cmdline([str(exe),str(document)]))
    window = None
    try:
        if not create(str(exe),cmd,None,None,False,0,None,str(package),C.byref(startup),C.byref(process)):
            raise C.WinError(C.get_last_error())
        close(process.thread)
        found = set()
        @enum_callback
        def inspect(hwnd,_):
            nonlocal window
            pid=W.DWORD()
            pid_for(hwnd,C.byref(pid))
            if pid.value == process.pid:
                title=C.create_unicode_buffer(512)
                get_title(hwnd,title,len(title))
                if title.value:
                    found.add(title.value)
                menu=get_menu(hwnd)
                if menu and {42837,42838}.issubset(command_ids(menu)) and "Microsoft Chat" in title.value:
                    window=hwnd
            return True
        for _ in range(160):
            if wait(process.handle,0) == 0:
                raise RuntimeError("Original client exited during startup")
            windows(desk,inspect,0)
            if window:
                @enum_callback
                def inspect_document(child, _):
                    caption = C.create_unicode_buffer(512)
                    get_title(child,caption,len(caption))
                    if caption.value:
                        found.add(caption.value)
                    return True
                children(window,inspect_document,0)
                if any(document.stem.lower() in title.lower() for title in found):
                    break
            time.sleep(.1)
        if not window:
            raise RuntimeError(f"Original MDI frame with both Onyx menu commands missing: {found}")
        if not any(document.stem.lower() in title.lower() for title in found):
            raise RuntimeError(f"Supplied conversation did not become an MDI document: {sorted(found)[:36]}")
        handles=(W.HMODULE*1024)()
        size=W.DWORD()
        if not modules(process.handle,handles,C.sizeof(handles),C.byref(size)) or size.value>C.sizeof(handles):
            raise C.WinError(C.get_last_error())
        loaded=set()
        for entry in handles[:size.value//C.sizeof(W.HMODULE)]:
            path=C.create_unicode_buffer(32768)
            if not module_name(process.handle,entry,path,len(path)):
                raise C.WinError(C.get_last_error())
            dll=Path(path.value)
            if dll.name.lower().startswith(("qt6","classic_onyx_review")):
                if dll.parent.resolve() != package:
                    raise RuntimeError(f"Dependency outside extracted package: {dll}")
                loaded.add(dll.name.lower())
        if not {"qt6core.dll","qt6gui.dll","qt6widgets.dll","classic_onyx_review.dll"} <= loaded:
            raise RuntimeError(f"Missing packaged dependencies: {loaded}")
        print("Original conversation in MDI frame, both Onyx menu commands and package-local modules verified:",sorted(loaded),flush=True)
    finally:
        if process.handle:
            if window:
                post(window,0x10,0,0)
            if wait(process.handle,2500)!=0:
                terminate(process.handle,0)
                wait(process.handle,5000)
            close(process.handle)
        close_desktop(desk)


if __name__ == "__main__":
    run(*sys.argv[1:])
