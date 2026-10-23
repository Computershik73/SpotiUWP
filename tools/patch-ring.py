"""Builds ring for 32-bit ARM Windows without assembly.

ring (rustls' cryptography, through librespot's hyper-rustls) has ARM32
assembly only in ELF form: its build script assembles it for Linux-like
targets alone, yet its Rust code calls the assembly on every target_arch =
"arm". For thumbv7a-uwp-windows-msvchf that leaves the link with a few dozen
undefined ring_core_*_neon / *_nohw symbols.

ring also carries portable code for the architectures it has no assembly for
(Rust fallbacks for SHA-2, ChaCha20, GHASH and Montgomery multiplication, C
for AES, P-256/P-384 and X25519). This copy makes 32-bit ARM Windows one of
those:

  * every `all(target_arch = "arm", target_endian = "little")` in src/ also
    requires `not(target_os = "windows")`, so the generic paths are taken;
  * build.rs defines OPENSSL_NO_ASM for Windows ARM and leaves out the
    ARM-only sources (poly1305_arm.c and the .S files), which need the
    assembly;
  * crypto/fipsmodule/bn/internal.h takes its ARM branch (NEON Montgomery
    multiplication) only with assembly, else the generic bn_mul_mont, which
    the Rust fallback provides.

TLS here moves a few hundred kilobits per second at most (the API, images,
audio files), so the portable code is fast enough.

Idempotent. Usage: patch-ring.py <ring copy>
"""
import os
import re
import sys

root = sys.argv[1]
stamp = os.path.join(root, ".windows-arm-patched")
if os.path.exists(stamp):
    print("ring: already patched")
    sys.exit(0)

ARM = 'all(target_arch = "arm", target_endian = "little")'
ARM_NOT_WINDOWS = 'all(target_arch = "arm", target_endian = "little", not(target_os = "windows"))'
count = 0
for base, _dirs, files in os.walk(os.path.join(root, "src")):
    for name in files:
        if not name.endswith(".rs"):
            continue
        path = os.path.join(base, name)
        text = open(path, encoding="utf-8").read()
        if ARM in text:
            count += text.count(ARM)
            open(path, "w", encoding="utf-8", newline="").write(text.replace(ARM, ARM_NOT_WINDOWS))
if count < 40:
    sys.exit("ring: only %d ARM conditions found; the source has changed" % count)


def patch(rel, old, new):
    path = os.path.join(root, rel)
    text = open(path, encoding="utf-8").read()
    if text.count(old) != 1:
        sys.exit("ring: %s has changed (%r)" % (rel, old[:60]))
    open(path, "w", encoding="utf-8", newline="").write(text.replace(old, new))


patch("build.rs",
      '''    if !target.is_debug {
        let _ = c.define("NDEBUG", None);
    }''',
      '''    if !target.is_debug {
        let _ = c.define("NDEBUG", None);
    }

    // SpotifyWP81: no ARM assembly on Windows (tools/patch-ring.py).
    if target.os == WINDOWS && target.arch == ARM {
        let _ = c.define("OPENSSL_NO_ASM", None);
    }''')
patch("build.rs",
      '''    let core_srcs = sources_for_arch(&target.arch)
        .into_iter()
        .filter(|p| !is_perlasm(p))''',
      '''    let core_srcs = sources_for_arch(&target.arch)
        .into_iter()
        .filter(|p| !is_perlasm(p))
        // SpotifyWP81: the ARM-only sources need the assembly, which Windows
        // ARM does without (tools/patch-ring.py).
        .filter(|p| {
            !(target.os == WINDOWS
                && target.arch == ARM
                && RING_SRCS
                    .iter()
                    .any(|&(archs, f)| archs.len() == 1 && archs[0] == ARM && PathBuf::from(f) == *p))
        })''')
patch("crypto/fipsmodule/bn/internal.h",
      "#elif defined(OPENSSL_ARM)\n",
      "#elif defined(OPENSSL_ARM) && !defined(OPENSSL_NO_ASM)\n")
# The registry copy carries a checksum list Cargo checks against the files.
ck = os.path.join(root, ".cargo-checksum.json")
if os.path.exists(ck):
    os.remove(ck)
open(stamp, "w").write("patched\n")
print("ring: %d ARM conditions exclude Windows; build.rs and bn/internal.h patched" % count)
