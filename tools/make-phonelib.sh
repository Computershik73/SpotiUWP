#!/bin/bash
# build/phonelib: the libraries the ARM binaries link against
# (tools/make-phonelib.py). Run by tools/build.sh; safe to run again.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tools/env.sh"
W() { cygpath -w "$1"; }
rm -rf "$PHONELIB"
python "$(W "$ROOT/tools/make-phonelib.py")" "$(W "$PHONELIB")" \
  "$(W "$WINSDK/Lib/10.0.22621.0/um/arm")" "$(W "$LLVM_BIN")"
