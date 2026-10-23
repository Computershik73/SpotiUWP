#!/usr/bin/env python3
"""Teach windows-rs crates (windows-sys, windows) about 32-bit ARM Windows.

Adapted from gecko-w10m/tools/patch-windows-rs-arm32.py, which does the same
for the copies vendored into Gecko. windows-rs ships no Windows-on-ARM32
bindings: every item whose layout differs between architectures exists only
in an x86 flavour and a 64-bit flavour (aarch64, arm64ec, x86_64), and ARM32
is in neither, so the crate does not even compile for it.

ARM32 has to be put into one of the two groups, item by item:

  * If the x86 flavour is packed and the 64-bit flavour is not, the difference
    is an x86-only packing pragma. ARM32 aligns naturally, like the 64-bit
    targets, so it joins the 64-bit group. (This is the rule gecko-w10m applies
    to every item.)
  * Otherwise the difference is _WIN64: a field that exists only on 64-bit, or
    fields in another order (WSADATA, SERVENT, MEMORY_BASIC_INFORMATION). ARM32
    is not _WIN64, so it joins the x86 group. Putting WSADATA in the 64-bit
    group, as a blanket rule does, gives WSAStartup a struct with its fields
    in the wrong places.
  * An x86 item that is an alias (`pub use GetWindowLongW as
    GetWindowLongPtrW`) is the 32-bit spelling of the name, so ARM32 takes it.

A handful of types exist in no flavour ARM32 could share (CONTEXT, SLIST_HEADER
and friends); those are written out from winnt.h's ARM branch, as in gecko-w10m.

With --umbrella <SDK um/arm lib dir>, functions windows-sys binds to
kernel32.dll or advapi32.dll are re-bound to the api-set that the SDK's
umbrella libraries (WindowsApp.lib, OneCoreUap.lib) name for them. windows-sys
links by raw-dylib, straight to the DLL it names, and gecko-w10m found that
Windows 10 Mobile 1607 has no kernel32.dll or advapi32.dll at all; an api-set
name is resolved by each OS's own schema, which is how the rest of the
package imports these functions anyway. Functions the umbrella libraries do
not list keep their DLL.

Idempotent: a patched crate is recognised and left alone.

With --phone (the Windows Phone 8.1 build), functions bound to any DLL an
8.1 phone does not have are re-bound through tools/phoneapi.py instead.

Usage: patch-windows-rs-arm32.py [--umbrella <lib dir> | --phone] <crate src dir> [...]
"""
import os
import re
import sys

X86 = '#[cfg(target_arch = "x86")]'
WIDE = '#[cfg(any(target_arch = "aarch64", target_arch = "arm64ec", target_arch = "x86_64"))]'
X86_ARM = '#[cfg(any(target_arch = "arm", target_arch = "x86"))]'
WIDE_ARM = ('#[cfg(any(target_arch = "aarch64", target_arch = "arm", '
            'target_arch = "arm64ec", target_arch = "x86_64"))]')

MARKER = "// --- Windows on ARM32 (SpotifyUWP, after gecko-w10m) ---"

NAME_PATTERNS = [
    re.compile(r"\bimpl(?:<[^>]*>)?\s+[\w:<>, ]+\s+for\s+(\w+)"),
    re.compile(r"\bimpl(?:<[^>]*>)?\s+(\w+)"),
    re.compile(r"\bpub\s+use\s+[\w:]+\s+as\s+(\w+)"),
    re.compile(r"\bfn\s+(\w+)"),
    re.compile(r"\b(?:struct|union|enum|type|const|static|trait)\s+(\w+)"),
]

KERNEL_ARM = MARKER + """
// winnt.h's `_ARM_` branch: the same union as x86, except the trailing WORD is
// Reserved rather than CpuId.
#[repr(C)]
#[cfg(target_arch = "arm")]
#[derive(Clone, Copy)]
pub union SLIST_HEADER {
    pub Alignment: u64,
    pub Anonymous: SLIST_HEADER_0,
}
#[cfg(target_arch = "arm")]
impl Default for SLIST_HEADER {
    fn default() -> Self {
        unsafe { core::mem::zeroed() }
    }
}
#[repr(C)]
#[cfg(target_arch = "arm")]
#[derive(Clone, Copy, Default)]
pub struct SLIST_HEADER_0 {
    pub Next: SINGLE_LIST_ENTRY,
    pub Depth: u16,
    pub Reserved: u16,
}
"""

DEBUG_ARM = MARKER + """
// winnt.h's ARM CONTEXT: 13 GPRs, 4 control registers, the VFP/NEON save area
// as a union of 16 x 128-bit / 32 x 64-bit / 32 x 32-bit views, then the debug
// registers (ARM_MAX_BREAKPOINTS = 8, ARM_MAX_WATCHPOINTS = 1).
#[repr(C)]
#[cfg(target_arch = "arm")]
#[derive(Clone, Copy)]
pub union CONTEXT_0 {
    pub Q: [u64; 32],
    pub D: [u64; 32],
    pub S: [u32; 32],
}
#[cfg(target_arch = "arm")]
impl Default for CONTEXT_0 {
    fn default() -> Self {
        unsafe { core::mem::zeroed() }
    }
}
#[repr(C)]
#[cfg(target_arch = "arm")]
#[derive(Clone, Copy)]
pub struct CONTEXT {
    pub ContextFlags: CONTEXT_FLAGS,
    pub R0: u32,
    pub R1: u32,
    pub R2: u32,
    pub R3: u32,
    pub R4: u32,
    pub R5: u32,
    pub R6: u32,
    pub R7: u32,
    pub R8: u32,
    pub R9: u32,
    pub R10: u32,
    pub R11: u32,
    pub R12: u32,
    pub Sp: u32,
    pub Lr: u32,
    pub Pc: u32,
    pub Cpsr: u32,
    pub Fpscr: u32,
    pub Padding: u32,
    pub Anonymous: CONTEXT_0,
    pub Bvr: [u32; 8],
    pub Bcr: [u32; 8],
    pub Wvr: [u32; 1],
    pub Wcr: [u32; 1],
    pub Padding2: [u32; 2],
}
#[cfg(target_arch = "arm")]
impl Default for CONTEXT {
    fn default() -> Self {
        unsafe { core::mem::zeroed() }
    }
}
#[repr(C)]
#[cfg(target_arch = "arm")]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct UNWIND_HISTORY_TABLE_ENTRY {
    pub ImageBase: usize,
    pub FunctionEntry: *mut core::ffi::c_void,
}
#[cfg(target_arch = "arm")]
impl Default for UNWIND_HISTORY_TABLE_ENTRY {
    fn default() -> Self {
        unsafe { core::mem::zeroed() }
    }
}
"""

APPEND = {
    os.path.join("Windows", "Win32", "System", "Kernel", "mod.rs"): KERNEL_ARM,
    os.path.join("Windows", "Win32", "System", "Diagnostics", "Debug", "mod.rs"): DEBUG_ARM,
}


def item_name(lines, i):
    """The name of the item a #[cfg] on line i applies to."""
    for j in range(i + 1, min(i + 12, len(lines))):
        text = lines[j].strip()
        if not text or text.startswith("#["):
            continue
        for pat in NAME_PATTERNS:
            m = pat.search(text)
            if m:
                return m.group(1)
        return None
    return None


def is_packed(lines, i):
    """Whether the item whose #[cfg] is on line i carries a packed repr."""
    for j in range(max(0, i - 3), min(i + 4, len(lines))):
        if "#[repr(" in lines[j] and "packed" in lines[j]:
            return True
    return False


def is_alias(lines, i):
    for j in range(i + 1, min(i + 4, len(lines))):
        if re.search(r"\bpub\s+use\b.*\bas\b", lines[j]):
            return True
    return False


def patch_file(path):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    if X86 not in text or WIDE not in text:
        return 0, 0
    lines = text.split("\n")

    x86_items = {}
    wide_items = {}
    for i, line in enumerate(lines):
        s = line.strip()
        if s == X86:
            name = item_name(lines, i)
            if name:
                x86_items.setdefault(name, []).append(i)
        elif s == WIDE:
            name = item_name(lines, i)
            if name:
                wide_items.setdefault(name, []).append(i)

    # Decide per name. The struct (not its impl blocks) decides packing.
    to_x86, to_wide = 0, 0
    for name, wide_lines in wide_items.items():
        x86_lines = x86_items.get(name)
        if not x86_lines:
            # Only a 64-bit flavour exists: ARM32 can use it as it is.
            join_wide = True
        elif any(is_alias(lines, i) for i in x86_lines):
            join_wide = False
        else:
            x86_packed = any(is_packed(lines, i) for i in x86_lines)
            wide_packed = any(is_packed(lines, i) for i in wide_lines)
            join_wide = x86_packed and not wide_packed
        if join_wide:
            for i in wide_lines:
                lines[i] = lines[i].replace(WIDE, WIDE_ARM)
            to_wide += 1
        else:
            for i in x86_lines:
                lines[i] = lines[i].replace(X86, X86_ARM)
            to_x86 += 1

    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write("\n".join(lines))
    return to_x86, to_wide


def patch_crate(src):
    src = os.path.normpath(src)
    if not os.path.isdir(src):
        print("skip (not found): %s" % src)
        return
    stamp = os.path.join(src, ".arm32-patched")
    if os.path.exists(stamp):
        print("already patched: %s" % src)
        return
    total_x86, total_wide, files = 0, 0, 0
    for root, _dirs, names in os.walk(src):
        for name in names:
            if name.endswith(".rs"):
                a, b = patch_file(os.path.join(root, name))
                if a or b:
                    files += 1
                total_x86 += a
                total_wide += b
    for rel, block in APPEND.items():
        path = os.path.join(src, rel)
        if os.path.isfile(path):
            with open(path, encoding="utf-8") as f:
                text = f.read()
            if MARKER not in text:
                with open(path, "w", encoding="utf-8", newline="") as f:
                    f.write(text + "\n" + block)
    open(stamp, "w").write("patched\n")
    print("patched %s: %d files, %d names take the x86 (32-bit) layout, "
          "%d the natural-alignment one" % (src, files, total_x86, total_wide))


RELINK_FROM = {"kernel32.dll", "advapi32.dll"}
LINK_RE = re.compile(r'link!\("([A-Za-z0-9_.-]+\.dll)" "(\w+)" fn (\w+)')


def umbrella_map(libdir):
    """function name -> api-set DLL, from the SDK's umbrella import libraries
    (the same parse as gecko-w10m's gen-apiset-shims.py).

    libdir is a directory holding the Windows 10 umbrella libraries, or a
    ';'-separated list of import libraries: for Windows Phone 8.1 the phone
    SDK's WindowsPhoneCore.lib, whose api-set names an 8.1 phone resolves."""
    m = {}
    if os.path.isdir(libdir):
        libs = [os.path.join(libdir, lib) for lib in ("WindowsApp.lib", "OneCoreUAP.Lib", "OneCoreUap.lib")]
    else:
        libs = [p for p in libdir.split(";") if p]
    for path in libs:
        if not os.path.exists(path):
            continue
        d = open(path, "rb").read()
        off = 8
        while off + 60 <= len(d):
            size = int(d[off + 48:off + 58].decode(errors="replace").strip() or 0)
            body = d[off + 60:off + 60 + size]
            # An import object: Sig1 0, Sig2 0xFFFF, Version 0 (a non-zero
            # version is an anonymous object, as the phone SDK's libs carry).
            if body[:6] == bytes([0, 0, 0xFF, 0xFF, 0, 0]):
                end = body.index(bytes(1), 20)
                sym = body[20:end].decode(errors="replace")
                dll = body[end + 1:body.index(bytes(1), end + 1)].decode(errors="replace")
                m.setdefault(sym, dll.lower())
            off += 60 + size + (size & 1)
    return m


class PhoneMap:
    """--phone: bind through tools/phoneapi.py, which knows what an 8.1 phone
    has (its api-set schema and exports). Every function bound to a DLL the
    phone lacks (kernel32.dll, advapi32.dll, secur32.dll...) is re-bound to
    the name the phone resolves; one it has nowhere keeps its DLL, and
    tools/audit-imports.py fails the build if it is ever imported."""

    def __init__(self):
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import phoneapi
        self.phone = phoneapi.Phone()

    def target(self, dll, fn):
        if self.phone.has(dll, fn):
            return None
        return self.phone.resolve(fn, dll)


def relink_crate(src, umbrella):
    stamp = os.path.join(src, ".apiset-relinked")
    if os.path.exists(stamp):
        return
    changed = 0

    def repl(m):
        nonlocal changed
        dll, abi, fn = m.group(1), m.group(2), m.group(3)
        if isinstance(umbrella, PhoneMap):
            target = umbrella.target(dll, fn)
            if target and target.lower() != dll.lower():
                changed += 1
                return 'link!("%s" "%s" fn %s' % (target, abi, fn)
            return m.group(0)
        target = umbrella.get(fn)
        if dll.lower() in RELINK_FROM and target and target.startswith("api-ms-win-"):
            changed += 1
            return 'link!("%s" "%s" fn %s' % (target, abi, fn)
        return m.group(0)

    for root, _dirs, names in os.walk(src):
        for name in names:
            if not name.endswith(".rs"):
                continue
            path = os.path.join(root, name)
            text = open(path, encoding="utf-8").read()
            if "link!(" not in text:
                continue
            new = LINK_RE.sub(repl, text)
            if new != text:
                open(path, "w", encoding="utf-8", newline="").write(new)
    open(stamp, "w").write("relinked" + chr(10))
    print("re-bound %d functions to names the phone resolves in %s" % (changed, src))


def main():
    args = sys.argv[1:]
    umbrella = None
    if args and args[0] == "--phone":
        umbrella = PhoneMap()
        args = args[1:]
    elif len(args) >= 2 and args[0] == "--umbrella":
        umbrella = umbrella_map(args[1])
        print("umbrella libraries list %d functions" % len(umbrella))
        args = args[2:]
    if not args:
        print(__doc__)
        sys.exit(2)
    for crate in args:
        patch_crate(crate)
        if umbrella:
            relink_crate(os.path.normpath(crate), umbrella)


if __name__ == "__main__":
    main()
