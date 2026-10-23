"""Appx packer that writes a Windows 8.1-era block map (2010 namespace only, no b4).

Copied from butterscotch-wp81 (tools/pack2010.py).

makeappx (8.1 or 10 SDK alike) has the host OS's packaging API build the package, and on Windows 11
that API adds xmlns:b4="http://schemas.microsoft.com/appx/2021/blockmap" and b4:FileHash, which the
Windows Phone 8.1 deployment stack (2014) predates. This writes the zip itself, laid out like the
packages Visual Studio 2013/2015 made for Windows Phone 8.1 (the user's working Avito package and
Microsoft's VCLibs 12.0 Phone framework):
  - 64 KiB blocks, each hashed with SHA-256 over its uncompressed bytes;
  - deflated files are compressed block by block with a full flush after every block, so each block
    inflates on its own and its compressed size is the block map's Block Size; the 2-byte final
    deflate block that closes the stream belongs to no block (exactly as in those packages);
  - already compressed formats (png, ogg...) and empty files are stored;
  - zip item names percent-encoded as OPC part names (everything but A-Z a-z 0-9 - . _ ~ and /,
    which is what makeappx encodes), block map names with backslashes;
  - AppxManifest.xml as the last payload file, then AppxBlockMap.xml and [Content_Types].xml.
No data descriptors and no zip64 (packages stay under 4 GB). The manifest is not validated here
(build_app.py has makeappx do that). Sign the result with signtool sign /fd SHA256.

    python tools/pack2010.py <stage dir> <out.appx> [--store]
"""
import argparse
import base64
import hashlib
import os
import re
import struct
import sys
import time
import urllib.parse
import zlib
from xml.sax.saxutils import escape

BLOCK = 65536
# Content types makeappx gives these extensions; everything else is application/octet-stream
MIME = {"png": "image/png", "jpg": "image/jpeg", "jpeg": "image/jpeg", "gif": "image/gif",
        "exe": "application/x-msdownload", "dll": "application/x-msdownload", "txt": "text/plain",
        "xml": "application/vnd.ms-appx.manifest+xml"}
# Deflating these gains nothing (makeappx stores png too)
STORED = {"png", "jpg", "jpeg", "gif", "ogg", "oga", "opus", "mp3", "m4a", "aac", "wma", "flac", "mp4",
          "m4v", "ogv", "webm", "wmv", "zip", "7z", "gz", "bz2", "xz", "rar", "appx", "cab"}
# Footprint files: written by this packer or by signtool, never taken from the stage
RESERVED = {"appxmanifest.xml", "appxblockmap.xml", "[content_types].xml", "appxsignature.p7x"}
LIMIT = 0xFFFFFFFF


def part_name(rel):
    """OPC part name (zip item name) of a stage-relative path with forward slashes."""
    return urllib.parse.quote(rel, safe="/")


def extension(rel):
    last = rel.rsplit("/", 1)[-1]
    return last.rsplit(".", 1)[-1].lower() if "." in last else ""


def payload(stage):
    out = []
    for root, dirs, names in os.walk(stage):
        dirs.sort()
        for n in sorted(names):
            full = os.path.join(root, n)
            rel = os.path.relpath(full, stage).replace(os.sep, "/")
            if rel.lower() in RESERVED or rel.lower().startswith("appxmetadata/"):
                continue
            out.append((rel, full))
    manifest = os.path.join(stage, "AppxManifest.xml")
    if not os.path.isfile(manifest):
        sys.exit(f"no AppxManifest.xml in {stage}")
    out.append(("AppxManifest.xml", manifest))
    return out


def dos_time(ts):
    t = time.localtime(max(ts, 315532800))  # zip dates start in 1980
    return (t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec // 2), ((t.tm_year - 1980) << 9) | (t.tm_mon << 5) | t.tm_mday


class ZipWriter:
    """Just enough of a zip writer: local headers patched after the data, no data descriptors."""

    def __init__(self, path):
        self.f = open(path, "wb")
        self.entries = []  # (name bytes, method, time, date, crc, csize, usize, offset)

    def _header(self, name, method, tm, dt, crc, csize, usize):
        return struct.pack("<IHHHHHIIIHH", 0x04034B50, 20, 0, method, tm, dt, crc, csize, usize, len(name), 0) + name

    def begin(self, item, method, mtime):
        """Starts the entry for zip item name `item`; returns its local header size (the block map's
        LfhSize)."""
        name = item.encode("ascii")
        self.cur = [name, method, *dos_time(mtime), self.f.tell()]
        head = self._header(name, method, self.cur[2], self.cur[3], 0, 0, 0)
        self.f.write(head)
        self.crc, self.csize, self.usize = 0, 0, 0
        return len(head)

    def write(self, raw, out):
        """raw: the uncompressed bytes these output bytes stand for (for the CRC)."""
        self.crc = zlib.crc32(raw, self.crc)
        self.usize += len(raw)
        self.csize += len(out)
        self.f.write(out)

    def end(self):
        name, method, tm, dt, offset = self.cur
        end = self.f.tell()
        if end > LIMIT or self.usize > LIMIT:
            sys.exit("package would exceed 4 GB (no zip64 here): use --makeappx")
        self.f.seek(offset)
        self.f.write(self._header(name, method, tm, dt, self.crc, self.csize, self.usize))
        self.f.seek(end)
        self.entries.append((name, method, tm, dt, self.crc, self.csize, self.usize, offset))

    def add_bytes(self, item, data):
        """A footprint file, deflated in one piece (it is not in the block map)."""
        self.begin(item, 8, time.time())
        c = zlib.compressobj(zlib.Z_DEFAULT_COMPRESSION, zlib.DEFLATED, -15)
        self.write(data, c.compress(data) + c.flush(zlib.Z_FINISH))
        self.end()

    def close(self):
        start = self.f.tell()
        for name, method, tm, dt, crc, csize, usize, offset in self.entries:
            self.f.write(struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 20, 20, 0, method, tm, dt, crc, csize, usize,
                                     len(name), 0, 0, 0, 0, 0, offset) + name)
        size = self.f.tell() - start
        if len(self.entries) > 0xFFFF or self.f.tell() > LIMIT:
            sys.exit("too many files or over 4 GB for a zip without zip64: use --makeappx")
        self.f.write(struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(self.entries), len(self.entries), size, start, 0))
        self.f.close()


def add_file(z, rel, full, store_all):
    """Writes one payload file and returns its block map <File> element."""
    size = os.path.getsize(full)
    deflate = size > 0 and not store_all and extension(rel) not in STORED
    lfh = z.begin(part_name(rel), 8 if deflate else 0, os.path.getmtime(full))
    comp = zlib.compressobj(zlib.Z_DEFAULT_COMPRESSION, zlib.DEFLATED, -15) if deflate else None
    blocks = []
    with open(full, "rb") as f:
        while True:
            data = f.read(BLOCK)
            if not data:
                break
            digest = base64.b64encode(hashlib.sha256(data).digest()).decode()
            if comp:
                # full flush: the block ends byte-aligned with a fresh dictionary, so it inflates alone
                out = comp.compress(data) + comp.flush(zlib.Z_FULL_FLUSH)
                blocks.append('<Block Hash="%s" Size="%d"/>' % (digest, len(out)))
            else:
                out = data
                blocks.append('<Block Hash="%s"/>' % digest)
            z.write(data, out)
    if comp:
        z.write(b"", comp.flush(zlib.Z_FINISH))  # the empty final block, counted in no Block Size
    if z.usize != size:
        sys.exit(f"{full} changed while packing")
    z.end()
    name = escape(rel.replace("/", "\\"), {'"': "&quot;"})
    if not blocks:
        return '<File Name="%s" Size="0" LfhSize="%d"/>' % (name, lfh)
    return '<File Name="%s" Size="%d" LfhSize="%d">%s</File>' % (name, size, lfh, "".join(blocks))


def content_types(rels):
    defaults, overrides = {"xml"}, []
    for rel in rels:
        ext = extension(rel)
        # an extension OPC could not match literally (it would be percent-encoded) gets an override
        if re.fullmatch(r"[a-z0-9]+", ext):
            defaults.add(ext)
        else:
            overrides.append("/" + part_name(rel))
    xml = ['<?xml version="1.0" encoding="UTF-8" standalone="yes"?>',
           '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">']
    xml += ['<Default Extension="%s" ContentType="%s"/>' % (e, MIME.get(e, "application/octet-stream"))
            for e in sorted(defaults)]
    xml += ['<Override PartName="%s" ContentType="application/octet-stream"/>' % escape(p) for p in overrides]
    xml.append('<Override PartName="/AppxBlockMap.xml" ContentType="application/vnd.ms-appx.blockmap+xml"/>')
    xml.append("</Types>")
    return "".join(xml).encode("utf-8")


def pack(stage, out, store_all=False):
    """Packs the stage folder into out (unsigned). Returns the number of payload files."""
    entries = payload(stage)
    blockmap = ['<?xml version="1.0" encoding="UTF-8" standalone="no"?>',
                '<BlockMap xmlns="http://schemas.microsoft.com/appx/2010/blockmap" '
                'HashMethod="http://www.w3.org/2001/04/xmlenc#sha256">']
    if os.path.exists(out):
        os.remove(out)
    z = ZipWriter(out)
    try:
        for rel, full in entries:
            blockmap.append(add_file(z, rel, full, store_all))
        blockmap.append("</BlockMap>")
        z.add_bytes("AppxBlockMap.xml", "".join(blockmap).encode("utf-8"))
        z.add_bytes("[Content_Types].xml", content_types([rel for rel, _ in entries]))
        z.close()
    except BaseException:
        z.f.close()
        os.remove(out)
        raise
    return len(entries)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("stage")
    ap.add_argument("out")
    ap.add_argument("--store", action="store_true", help="store every file (no deflate)")
    a = ap.parse_args()
    n = pack(a.stage, a.out, a.store)
    print(f"packed {a.out}: {n} files, {os.path.getsize(a.out) / 2**20:.1f} MB")


if __name__ == "__main__":
    main()
