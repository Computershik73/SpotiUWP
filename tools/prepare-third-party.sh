#!/bin/bash
# Copies the windows-rs crates the dependency tree uses out of the cargo
# registry into core/third_party and patches them for 32-bit ARM Windows
# (tools/patch-windows-rs-arm32.py), and ring, which rustls uses, so that it
# builds without assembly there (tools/patch-ring.py). core/Cargo.toml's
# [patch.crates-io] points at these copies.
#
# librespot is copied from the local checkout (C:/librespot, read-only for
# this project) into core/third_party/librespot and patched there
# (tools/patch-librespot.py); core/Cargo.toml's librespot paths point at it.
# LIBRESPOT=<dir> takes another checkout; FRESH=1 copies it again.
#
# Run once after a fresh clone, and again whenever Cargo.lock moves one of
# these crates to another version (the [patch] entries name the versions).
#
# For Windows Phone 8.1, windows-sys functions bound to a DLL an 8.1 phone
# does not have (kernel32.dll, advapi32.dll, secur32.dll) are re-bound to the
# name the phone resolves (--phone, tools/phoneapi.py).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tools/env.sh"
CORE="$ROOT/core"
TP="$CORE/third_party"
CRATES=(windows-sys-0.61.2 windows-sys-0.59.0 windows-0.61.3 ntapi-0.4.3 ring-0.17.14)

mkdir -p "$TP"
# The registry sources exist once cargo has fetched the dependency graph.
# The manifest's [patch] section names the very directories made here, so the
# fetch runs on a copy of the manifest without it.
REG="$(ls -d "$HOME"/.cargo/registry/src/index.crates.io-*/ 2>/dev/null | head -1)"
missing=0
for c in "${CRATES[@]}"; do [ -d "$TP/$c" ] || [ -d "$REG/$c" ] || missing=1; done
if [ "$missing" = 1 ]; then
  TMPM="$(mktemp -d)"
  sed '/^\[patch.crates-io\]/,$d' "$CORE/Cargo.toml" > "$TMPM/Cargo.toml"
  cp "$CORE/Cargo.lock" "$TMPM/" 2>/dev/null || true
  mkdir -p "$TMPM/src" && touch "$TMPM/src/lib.rs"
  ( cd "$TMPM" && cargo +nightly fetch >/dev/null )
  rm -rf "$TMPM"
  REG="$(ls -d "$HOME"/.cargo/registry/src/index.crates.io-*/ | head -1)"
fi
for c in "${CRATES[@]}"; do
  if [ ! -d "$TP/$c" ]; then
    [ -d "$REG/$c" ] || { echo "not in the cargo registry: $c" >&2; exit 1; }
    cp -r "$REG/$c" "$TP/$c"
    rm -f "$TP/$c/.cargo-ok" "$TP/$c/.cargo_vcs_info.json"
  fi
  case "$c" in
    ntapi-*) python "$(cygpath -w "$ROOT/tools/patch-ntapi-arm32.py")" "$(cygpath -w "$TP/$c")" ;;
    ring-*)  python "$(cygpath -w "$ROOT/tools/patch-ring.py")" "$(cygpath -w "$TP/$c")" ;;
    *)       python "$(cygpath -w "$ROOT/tools/patch-windows-rs-arm32.py")" --phone "$(cygpath -w "$TP/$c/src")" ;;
  esac
done

LIBRESPOT="${LIBRESPOT:-/c/librespot}"
if [ "${FRESH:-0}" = 1 ] || [ ! -d "$TP/librespot" ]; then
  rm -rf "$TP/librespot"
  mkdir -p "$TP/librespot"
  ( cd "$LIBRESPOT" && tar --exclude=./target --exclude=./.git -cf - . ) | ( cd "$TP/librespot" && tar -xf - )
fi
python "$(cygpath -w "$ROOT/tools/patch-librespot.py")" "$(cygpath -w "$TP/librespot")"
