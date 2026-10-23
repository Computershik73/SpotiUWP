"""Extracts one GPT partition (MainOS by default) of a Windows Phone FFU
firmware image into a sparse raw file, which 7-Zip then reads as NTFS.

How tools/wp81-surface.json.gz was made from a Lumia 920 Windows Phone 8.1
image (RM-821 3051.50009.1424.0008):

    python tools/ffu-partition.py <image.ffu> mainos.img
    7z e mainos.img "Windows/System32/*.dll" -osys32
    python tools/wp81-surface.py sys32 tools/wp81-surface.json.gz

Only FFU version 1 (Windows Phone 8.x, Windows 10 Mobile) with blocks
written from the start of the disk. Windows 10 Mobile's MainOS files are
WOF-compressed, which 7-Zip does not expand.

Usage: ffu-partition.py <image.ffu> <out.img> [partition name]
"""
import struct, sys, subprocess

ffu, out = sys.argv[1], sys.argv[2]
want = sys.argv[3] if len(sys.argv) > 3 else 'MainOS'
f = open(ffu, 'rb')

def rd(n):
    b = f.read(n)
    assert len(b) == n
    return b

# Security header
cb, sig, chunk_kb, alg, cat_size, hash_size = struct.unpack('<I12sIIII', rd(32))
assert sig == b'SignedImage ', sig
chunk = chunk_kb * 1024
def align():
    pos = f.tell()
    if pos % chunk:
        f.seek(pos + chunk - pos % chunk)
f.seek(cb)
f.seek(f.tell() + cat_size + hash_size)
align()
# Image header
base = f.tell()
cb2, sig2, manifest_len, chunk2 = struct.unpack('<I12sII', rd(24))
assert sig2 == b'ImageFlash  ', sig2
f.seek(base + cb2)
manifest = rd(manifest_len).decode('ascii', 'replace')
align()
# Store header
st = rd(4 + 2 * 4 + 192 + 4 * 11)
(upd, maj, mnr, ffmaj, ffmin) = struct.unpack('<IHHHH', st[:12])
platform = st[12:204].split(b'\0')[0].decode()
(blocksize, wd_count, wd_len, vd_count, vd_len, it_idx, it_cnt, fo_idx, fo_cnt, fin_idx, fin_cnt) = struct.unpack('<11I', st[204:248])
print('platform', platform, 'block', blocksize, 'write descriptors', wd_count)
f.seek(f.tell() + vd_len)
wd = rd(wd_len)
align()
data_start = f.tell()
descs = []
off = 0
for i in range(wd_count):
    loc_count, block_count = struct.unpack('<II', wd[off:off + 8])
    off += 8
    locs = []
    for j in range(loc_count):
        method, idx = struct.unpack('<II', wd[off:off + 8])
        off += 8
        locs.append((method, idx))
    descs.append((locs, block_count))

# Map disk block index -> file offset (from-begin locations only)
blockmap = {}
pos = data_start
for locs, n in descs:
    for method, idx in locs:
        if method == 0:
            for k in range(n):
                blockmap[idx + k] = pos + k * blocksize
    pos += n * blocksize
print('blocks mapped', len(blockmap))

def read_disk(byte_off, n):
    outb = bytearray()
    while n > 0:
        b = byte_off // blocksize
        o = byte_off % blocksize
        take = min(n, blocksize - o)
        if b in blockmap:
            f.seek(blockmap[b] + o)
            outb += f.read(take)
        else:
            outb += bytes(take)
        byte_off += take
        n -= take
    return bytes(outb)

hdr = read_disk(512, 512)
assert hdr[:8] == b'EFI PART', hdr[:8]
pe_lba, pe_count, pe_size = struct.unpack('<QII', hdr[72:88])
entries = read_disk(pe_lba * 512, pe_count * pe_size)
target = None
for i in range(pe_count):
    e = entries[i * pe_size:(i + 1) * pe_size]
    if e[:16] == bytes(16):
        continue
    first, last = struct.unpack('<QQ', e[32:48])
    name = e[56:128].decode('utf-16-le').split('\0')[0]
    print('  %-20s %10d..%10d (%d MB)' % (name, first, last, (last - first + 1) * 512 // 2**20))
    if name == want:
        target = (first, last)
if not target:
    sys.exit('no partition ' + want)
first, last = target
start = first * 512
size = (last - first + 1) * 512
o = open(out, 'wb')
o.close()
subprocess.run(['fsutil', 'sparse', 'setflag', out], check=True, capture_output=True)
o = open(out, 'r+b')
o.truncate(size)
written = 0
for b, fo in sorted(blockmap.items()):
    bs, be = b * blocksize, (b + 1) * blocksize
    if be <= start or bs >= start + size:
        continue
    lo, hi = max(bs, start), min(be, start + size)
    f.seek(fo + (lo - bs))
    o.seek(lo - start)
    o.write(f.read(hi - lo))
    written += hi - lo
o.close()
print('wrote %d MB of %d MB into %s' % (written // 2**20, size // 2**20, out))
