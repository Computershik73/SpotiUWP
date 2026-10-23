"""Makes build/phonelib: the libraries the ARM binaries link against instead
of the Windows 10 SDK's (see tools/env.sh).

  mincore.lib   the Windows Phone 8.1 SDK's WindowsPhoneCore.lib under the
                name the Rust target's specification links (`mincore.lib`):
                the documented Win32 surface of an 8.1 phone app, bound to the
                api-set names the phone resolves.
  kernel32.lib  everything else Windows 8.1 and Windows 10 Mobile have that an
                8.1 phone's own DLLs export too (tools/phoneapi.py): the
                console, process environment, registry and legacy functions
                the static C runtime and Rust's std name. Each is bound by an
                api-set name the phone's schema maps to the DLL that exports
                it -- never by kernel32.dll, which an 8.1 phone does not have.
  ntdll.lib     the Windows SDK's: ntdll.dll is the one DLL every Windows has,
                and std and mio call a few native functions (NtCreateFile,
                NtDeviceIoControlFile for the AFD socket poller, ...).
  advapi32.lib, userenv.lib, dbghelp.lib, synchronization.lib, WindowsApp.lib,
  credui.lib, secur32.lib, bcrypt.lib, crypt32.lib, ole32.lib, shell32.lib,
  user32.lib, iphlpapi.lib
                empty: Rust's std and crates name these libraries; whatever of
                theirs is used comes from the libraries above, or fails the
                link.

Usage: make-phonelib.py <out dir> <Windows SDK um/arm (for ntdll.lib)> <llvm bin>
"""
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phoneapi  # noqa: E402

out, sdk_um, llvm = sys.argv[1:4]
os.makedirs(out, exist_ok=True)
work = os.path.join(out, "defs")
os.makedirs(work, exist_ok=True)

phone = phoneapi.Phone()
shutil.copyfile(os.path.join(phoneapi.WPK_LIB, "WindowsPhoneCore.lib"), os.path.join(out, "mincore.lib"))
shutil.copyfile(os.path.join(sdk_um, "ntdll.lib"), os.path.join(out, "ntdll.lib"))

# kernel32.lib: the functions of Windows 8.1's mincore and Windows 10's
# umbrella libraries that the phone has and its SDK does not list.
by_dll = {}
for func in sorted(set(phone.mincore81) | set(phone.umbrella10)):
    if func in phone.sdk or func.startswith("__"):
        continue
    dll = phone.resolve(func)
    if dll and dll.startswith("api-"):
        by_dll.setdefault(dll, []).append(func)
libs = []
for dll, funcs in sorted(by_dll.items()):
    stem = dll[:-4]
    deff = os.path.join(work, stem + ".def")
    with open(deff, "w", encoding="ascii") as f:
        f.write("LIBRARY %s\nEXPORTS\n" % dll)
        for fn in funcs:
            f.write("    %s\n" % fn)
    lib = os.path.join(work, stem + ".lib")
    subprocess.run([os.path.join(llvm, "llvm-dlltool.exe"), "-m", "arm", "-d", deff, "-l", lib], check=True)
    libs.append(lib)
subprocess.run([os.path.join(llvm, "llvm-lib.exe"), "/nologo", "/out:" + os.path.join(out, "kernel32.lib")] + libs,
               check=True)
print("phonelib: kernel32.lib binds %d functions through %d api-sets"
      % (sum(map(len, by_dll.values())), len(by_dll)))

for name in ("advapi32.lib", "userenv.lib", "dbghelp.lib", "synchronization.lib", "WindowsApp.lib",
             "credui.lib", "secur32.lib", "bcrypt.lib", "crypt32.lib", "ole32.lib", "shell32.lib",
             "user32.lib", "iphlpapi.lib"):
    with open(os.path.join(out, name), "wb") as f:
        f.write(b"!<arch>\n")
print("phonelib: %s" % out)
