#!/usr/bin/env python3
"""Let ntapi (the NT native API bindings sysinfo uses) build for 32-bit ARM.

ntapi switches itself off for any architecture but x86, x86_64 and aarch64.
Its per-architecture items differ by pointer width (_WIN64), so 32-bit ARM
takes the x86 flavour of each -- except the few that read the TEB through the
fs/gs segment registers in inline x86 assembly, which have no ARM meaning and
are left out, as they already are on aarch64.

Usage: patch-ntapi-arm32.py <ntapi crate dir>
"""
import os
import re
import sys


def main():
    src = os.path.join(sys.argv[1], "src")
    stamp = os.path.join(src, ".arm32-patched")
    if os.path.exists(stamp):
        print("already patched: %s" % src)
        return
    n = 0
    for root, _dirs, names in os.walk(src):
        for name in names:
            if not name.endswith(".rs"):
                continue
            path = os.path.join(root, name)
            text = open(path, encoding="utf-8").read()
            old = text
            text = text.replace(
                'any(target_arch = "x86", target_arch = "x86_64", target_arch = "aarch64")',
                'any(target_arch = "x86", target_arch = "x86_64", target_arch = "aarch64", target_arch = "arm")')
            text = text.replace('not(target_arch = "aarch64")',
                                'not(any(target_arch = "aarch64", target_arch = "arm"))')
            text = text.replace('any(target_arch = "x86", target_arch = "aarch64")',
                                'any(target_arch = "x86", target_arch = "aarch64", target_arch = "arm")')
            text = re.sub(r'cfg\(target_arch = "x86"\)',
                          'cfg(any(target_arch = "x86", target_arch = "arm"))', text)
            if text != old:
                open(path, "w", encoding="utf-8", newline="").write(text)
                n += 1
    open(stamp, "w").write("patched\n")
    print("patched ntapi for arm: %d files" % n)


if __name__ == "__main__":
    main()
