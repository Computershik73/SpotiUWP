"""Fails when a binary of the package imports something a Windows Phone 8.1
phone cannot resolve.

Every import (and delay import) of every .exe/.dll given is checked against
the phone's api-set schema and the exports of its System32 DLLs
(tools/wp81-surface.json.gz, via tools/phoneapi.py): the DLL must exist on the
phone -- an api-set its schema maps, a system DLL, or a DLL of the package --
and export the function, by name or by ordinal. Delay imports are reported
but are not fatal: they bind only when first called.

Usage: audit-imports.py <stage dir> <binary> [...]
"""
import gzip
import json
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phoneapi  # noqa: E402


def read_pe(path):
    d = open(path, "rb").read()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    nsec = struct.unpack_from("<H", d, pe + 6)[0]
    optsize = struct.unpack_from("<H", d, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", d, opt)[0]
    ddir = opt + (96 if magic == 0x10B else 112)
    secs = []
    for i in range(nsec):
        s = opt + optsize + 40 * i
        vsize, va, rsize, rptr = struct.unpack_from("<IIII", d, s + 8)
        secs.append((va, max(vsize, rsize), rptr))

    def off(rva):
        for va, size, rptr in secs:
            if va <= rva < va + size:
                return rptr + rva - va
        raise ValueError("rva %x" % rva)

    def cstr(o):
        return d[o:d.index(b"\0", o)].decode(errors="replace")

    out = []  # (dll, name or None, ordinal or None, delayed)
    irva = struct.unpack_from("<I", d, ddir + 8)[0]
    if irva:
        o = off(irva)
        while True:
            ilt, _, _, name, iat = struct.unpack_from("<IIIII", d, o)
            if not name:
                break
            dll = cstr(off(name))
            t = off(ilt or iat)
            while True:
                v = struct.unpack_from("<I", d, t)[0]
                if not v:
                    break
                if v & 0x80000000:
                    out.append((dll, None, v & 0xFFFF, False))
                else:
                    out.append((dll, cstr(off(v) + 2), None, False))
                t += 4
            o += 20
    drva = struct.unpack_from("<I", d, ddir + 13 * 8)[0]
    if drva:
        o = off(drva)
        while True:
            attrs, name, _hmod, iat, int_, _bound, _unload, _ts = struct.unpack_from("<8I", d, o)
            if not name:
                break
            dll = cstr(off(name))
            t = off(int_)
            while True:
                v = struct.unpack_from("<I", d, t)[0]
                if not v:
                    break
                if v & 0x80000000:
                    out.append((dll, None, v & 0xFFFF, True))
                else:
                    out.append((dll, cstr(off(v) + 2), None, True))
                t += 4
            o += 32
    return out


def local_exports(path):
    """The names a DLL of the package exports."""
    d = open(path, "rb").read()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    nsec = struct.unpack_from("<H", d, pe + 6)[0]
    optsize = struct.unpack_from("<H", d, pe + 20)[0]
    opt = pe + 24
    ddir = opt + 96
    secs = []
    for i in range(nsec):
        s = opt + optsize + 40 * i
        vsize, va, rsize, rptr = struct.unpack_from("<IIII", d, s + 8)
        secs.append((va, max(vsize, rsize), rptr))

    def off(rva):
        for va, size, rptr in secs:
            if va <= rva < va + size:
                return rptr + rva - va
        return None

    rva = struct.unpack_from("<I", d, ddir)[0]
    names = set()
    if rva:
        o = off(rva)
        nnames, _, anames = struct.unpack_from("<III", d, o + 24)
        no = off(anames)
        for i in range(nnames):
            n = off(struct.unpack_from("<I", d, no + 4 * i)[0])
            names.add(d[n:d.index(b"\0", n)].decode())
    return names


def main():
    stage = sys.argv[1]
    phone = phoneapi.Phone()
    ords =json.load(gzip.open(os.path.join(phoneapi.HERE, "wp81-surface.json.gz"), "rt"))["ordinals"]
    packaged = {}
    for root, _dirs, files in os.walk(stage):
        for f in files:
            if f.lower().endswith(".dll"):
                packaged[f.lower()] = os.path.join(root, f)
    failed = 0
    for path in sys.argv[2:]:
        imports = read_pe(path)
        bad, delayed_bad = [], []
        for dll, name, ordinal, delayed in imports:
            low = dll.lower()
            if low in packaged:
                ok = name is None or name in local_exports(packaged[low])
            elif name is None:
                host = phone.host(low)
                ok = bool(host) and str(ordinal) in ords.get(host, {})
            else:
                ok = phone.has(low, name)
            if not ok:
                (delayed_bad if delayed else bad).append("%s!%s" % (dll, name or "#%d" % ordinal))
        print("audit: %s: %d imports" % (os.path.basename(path), len(imports)))
        for b in delayed_bad:
            print("    delay-loaded, not on an 8.1 phone (fails only if called): " + b)
        for b in bad:
            print("    NOT ON AN 8.1 PHONE: " + b)
        failed += len(bad)
    if failed:
        sys.exit("audit: %d import(s) an 8.1 phone cannot resolve" % failed)


if __name__ == "__main__":
    main()
