"""What a Windows Phone 8.1 phone actually has: its api-set schema and the
exports of every DLL in System32, as tools/wp81-surface.json.gz.

Made once from a phone firmware image: the MainOS partition of an 8.1 FFU
(Lumia 920, RM-821, 3051.50009.1424.0008: Windows Phone 8.10.14xxx),
taken out with tools/ffu-partition.py, System32's DLLs extracted from it
with 7-Zip. tools/audit-imports.py checks every
binary of the package against the result, so an import the phone cannot
resolve fails the build instead of the app's start on the phone.

Usage: wp81-surface.py <dir of System32 DLLs> <out .json.gz>
"""
import gzip
import json
import os
import struct
import sys


def sections(d):
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    assert d[pe:pe + 4] == b"PE\0\0"
    nsec = struct.unpack_from("<H", d, pe + 6)[0]
    optsize = struct.unpack_from("<H", d, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", d, opt)[0]
    ddir = opt + (96 if magic == 0x10B else 112)
    secs = []
    for i in range(nsec):
        s = opt + optsize + 40 * i
        name = d[s:s + 8].rstrip(b"\0").decode(errors="replace")
        vsize, va, rsize, rptr = struct.unpack_from("<IIII", d, s + 8)
        secs.append((name, va, max(vsize, rsize), rptr, rsize))
    return pe, opt, ddir, secs


def rva2off(secs, rva):
    for name, va, size, rptr, rsize in secs:
        if va <= rva < va + size:
            return rptr + (rva - va)
    return None


def cstr(d, off):
    end = d.index(b"\0", off)
    return d[off:end].decode(errors="replace")


def exports(path, with_ordinals=False):
    """Exported names; with_ordinals: also {ordinal: name or ""}."""
    d = open(path, "rb").read()
    empty = ([], {}) if with_ordinals else []
    try:
        pe, opt, ddir, secs = sections(d)
    except Exception:
        return empty
    rva, size = struct.unpack_from("<II", d, ddir)
    if not rva:
        return empty
    off = rva2off(secs, rva)
    if off is None:
        return empty
    (_, _, _, _, _, base, nfuncs, nnames, afuncs, anames, aords) = struct.unpack_from("<IIHHIIIIIII", d, off)
    names = []
    noff = rva2off(secs, anames)
    ooff = rva2off(secs, aords)
    ordinals = {}
    foff = rva2off(secs, afuncs)
    for i in range(nfuncs):
        if struct.unpack_from("<I", d, foff + 4 * i)[0]:
            ordinals[base + i] = ""
    for i in range(nnames):
        nrva = struct.unpack_from("<I", d, noff + 4 * i)[0]
        name = cstr(d, rva2off(secs, nrva))
        names.append(name)
        idx = struct.unpack_from("<H", d, ooff + 2 * i)[0]
        ordinals[base + idx] = name
    return (names, ordinals) if with_ordinals else names


def apisets(path):
    """The Windows 8.1 (version 4) schema in apisetschema.dll's .apiset section."""
    d = open(path, "rb").read()
    pe, opt, ddir, secs = sections(d)
    sec = [s for s in secs if s[0] == ".apiset"][0]
    base = sec[3]
    version, size, flags, count = struct.unpack_from("<IIII", d, base)
    assert version == 4, "schema version %d" % version
    out = {}
    for i in range(count):
        eflags, noff, nlen, aoff, alen, doff = struct.unpack_from("<IIIIII", d, base + 16 + 24 * i)
        name = d[base + noff:base + noff + nlen].decode("utf-16-le").lower()
        vflags, vcount = struct.unpack_from("<II", d, base + doff)
        hosts = []
        for j in range(vcount):
            f2, nn, nl, vo, vl = struct.unpack_from("<IIIII", d, base + doff + 8 + 20 * j)
            hosts.append(d[base + vo:base + vo + vl].decode("utf-16-le").lower())
        out["api-" + name] = hosts[0] if hosts else ""
    return out


ORDINAL_DLLS = ("ws2_32.dll", "oleaut32.dll")


def main():
    src, dst = sys.argv[1:3]
    sets = apisets(os.path.join(src, "apisetschema.dll"))
    dlls = {}
    ordinals = {}
    for name in sorted(os.listdir(src)):
        if name.lower().endswith(".dll"):
            names, ords = exports(os.path.join(src, name), True)
            dlls[name.lower()] = sorted(set(names))
            # Libraries apps import from by ordinal (the SDK's import
            # libraries for these bind some functions that way).
            if name.lower() in ORDINAL_DLLS:
                ordinals[name.lower()] = {str(k): v for k, v in sorted(ords.items())}
    data = {"source": "Windows Phone 8.1, Lumia 920 RM-821 3051.50009.1424.0008",
            "apisets": sets, "dlls": dlls, "ordinals": ordinals}
    with gzip.open(dst, "wt", encoding="utf-8") as f:
        json.dump(data, f, separators=(",", ":"), sort_keys=True)
    print("%d api-sets, %d DLLs, %d exports" % (len(sets), len(dlls), sum(map(len, dlls.values()))))


if __name__ == "__main__":
    main()
