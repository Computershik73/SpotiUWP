"""Where a Win32 function lives on a Windows Phone 8.1 phone.

The build binds every system function by an api-set name the phone
resolves, never by kernel32.dll or advapi32.dll (an 8.1 phone has neither;
see tools/wp81-surface.py). For a function name, `resolve` answers with the
DLL to import it from:

  1. the phone SDK's WindowsPhoneCore.lib, the documented surface of an 8.1
     app, and its other import libraries (ws2_32.lib, ...);
  2. the Windows 8.1 SDK's mincore.lib (same OS generation, more of it), then
     the Windows 10 SDK's umbrella libraries for 15063 (Windows 10 Mobile
     runs 8.1 packages too, so a name both know is best) -- each only when
     the phone's api-set schema has that set and the DLL it maps to exports
     the function;
  3. the set Windows names a host by (kernel32legacy.dll through
     api-ms-win-core-kernel32-legacy-l1-1-0), when that host exports the
     function: the loader maps a whole set to its host and then looks the
     name up there.

A few DLLs a phone has but binaries name otherwise are aliased
(secur32.dll -> sspicli.dll).

The phone's schema and exports come from tools/wp81-surface.json.gz.
"""
import gzip
import json
import os
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
WPK_LIB = os.environ.get("WPK_LIB", r"C:\Program Files (x86)\Windows Phone Kits\8.1\lib\ARM").replace("/", "\\")
MINCORE81 = os.environ.get("MINCORE81", r"C:\Program Files (x86)\Windows Kits\8.1\Lib\winv6.3\um\x64\mincore.lib")
UMBRELLA10 = os.environ.get("UMBRELLA10", r"C:\Program Files (x86)\Windows Kits\10\Lib\10.0.15063.0\um\arm")

# DLLs a desktop binding names that the phone has under another name.
ALIASES = {"secur32.dll": "sspicli.dll"}
# Hosts a function is preferably bound through, in order, when only the
# schema can say (rule 3): the contracts Windows itself uses for them.
PREFERRED_SETS = {
    "kernel32legacy.dll": "api-ms-win-core-kernel32-legacy-l1-1-0",
}


def implib_entries(path):
    """(symbol, dll) for every short import object of a COFF .lib."""
    d = open(path, "rb").read()
    out = []
    if d[:8] != b"!<arch>\n":
        return out
    off = 8
    while off + 60 <= len(d):
        size = int(d[off + 48:off + 58].decode(errors="replace").strip() or 0)
        body = d[off + 60:off + 60 + size]
        if body[:6] == bytes([0, 0, 0xFF, 0xFF, 0, 0]) and len(body) >= 20:
            end = body.index(b"\0", 20)
            sym = body[20:end].decode(errors="replace")
            dll = body[end + 1:body.index(b"\0", end + 1)].decode(errors="replace")
            out.append((sym, dll))
        off += 60 + size + (size & 1)
    return out


class Phone:
    def __init__(self):
        data = json.load(gzip.open(os.path.join(HERE, "wp81-surface.json.gz"), "rt", encoding="utf-8"))
        self.apisets = data["apisets"]          # "api-ms-win-core-...-l1-1-0" -> host dll
        self.exports = {k: set(v) for k, v in data["dlls"].items()}
        self.sdk = {}
        for lib in sorted(os.listdir(WPK_LIB)):
            if lib.lower().endswith(".lib"):
                for sym, dll in implib_entries(os.path.join(WPK_LIB, lib)):
                    self.sdk.setdefault(sym, dll.lower())
        self.mincore81 = {}
        if os.path.exists(MINCORE81):
            for sym, dll in implib_entries(MINCORE81):
                self.mincore81.setdefault(sym, dll.lower())
        self.umbrella10 = {}
        for lib in ("WindowsApp.lib", "OneCoreUAP.Lib"):
            path = os.path.join(UMBRELLA10, lib)
            if os.path.exists(path):
                for sym, dll in implib_entries(path):
                    if dll.lower().startswith("api-"):
                        self.umbrella10.setdefault(sym, dll.lower())
        # host dll -> the api-sets mapping to it, sorted, for rule 3
        self.sets_of = {}
        for name, host in sorted(self.apisets.items()):
            if host:
                self.sets_of.setdefault(host, []).append(name)

    def host(self, dll):
        """The DLL that serves an import named `dll` on the phone, or None."""
        dll = dll.lower()
        if dll.endswith(".dll"):
            stem = dll[:-4]
        else:
            stem, dll = dll, dll + ".dll"
        if stem.startswith("api-") or stem.startswith("ext-"):
            host = self.apisets.get(stem)
            return host or None
        return dll if dll in self.exports else None

    def has(self, dll, func):
        h = self.host(dll)
        return bool(h) and func in self.exports.get(h, ())

    def resolve(self, func, named=None):
        """The DLL name to import `func` from, or None if the phone lacks it."""
        if named:
            n = ALIASES.get(named.lower(), named.lower())
            if not (n.startswith("api-") or n in ("kernel32.dll", "advapi32.dll")) and self.has(n, func):
                return n
        for table in (self.sdk, self.mincore81, self.umbrella10):
            dll = table.get(func)
            if dll and self.has(dll, func):
                return dll
        # Rule 3: through the set Windows itself names that host by. Not any
        # set of the host: the same set may map elsewhere on other Windows
        # (the build scripts of the Rust crates run on the PC with these
        # bindings too).
        for host, pref in PREFERRED_SETS.items():
            if pref and func in self.exports.get(host, ()) and self.apisets.get(pref) == host:
                return pref + ".dll"
        return None
