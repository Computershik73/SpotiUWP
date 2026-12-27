#!/bin/bash
# Builds SpotiWP_<version>_ARM.appx for Windows Phone 8.1 (32-bit ARM). It
# installs on Windows 10 Mobile too.
#
#   tools/build.sh             the package, under a new version number
#   tools/build.sh unsigned    the same, not signed (Visual Studio deploys
#                              unsigned packages to a developer-unlocked 8.1
#                              phone)
#
# Steps, in the order below:
#   0. build/phonelib (what an 8.1 phone has, as import libraries) and the
#      C++/WinRT projection of the phone's Windows.winmd
#   1. the Rust core (librespot) -> spotifycore.dll
#   2. the C++/WinRT app -> SpotifyWP81.exe (the screens) and
#      SpotifyAudio.dll (the background audio task, where the core runs)
#   3. PE fix-ups from gecko-w10m (CFG, Thumb pointers) and the import
#      audit against an 8.1 phone's own System32 (tools/audit-imports.py)
#   4. staging: assets, strings, manifest, resources.pri
#   5. the package, with a 2010 block map (tools/pack2010.py), and signing
#
# Toolchain and paths: tools/env.sh. The signing certificate: SIGN_PFX
# (default: gecko-w10m's, CN=Computershik, which the user's phones trust) and
# SIGN_PASSWORD; PUBLISHER must be its subject.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tools/env.sh"
# Settings of this machine that do not belong in the repository (the signing
# password, other paths): tools/local.env, read when it is there.
if [ -f "$ROOT/tools/local.env" ]; then source "$ROOT/tools/local.env"; fi

SIGN=1
for arg in "$@"; do
  case "$arg" in
    unsigned) SIGN=0 ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

APP="$ROOT/app/SpotifyWP81"
OUT="$ROOT/build"
STAGE="$OUT/stage"
OBJ="$OUT/obj/app"
CORE="$ROOT/core"
PROJ="$OUT/winrt81"
W() { cygpath -w "$1"; }

# The fourth field of the version counts builds and never goes back, so every
# package installs over one from an earlier run.
COUNTER="$APP/build-number.txt"
[ -f "$COUNTER" ] || echo 0 > "$COUNTER"
BUILD="$(( $(tr -cd '0-9' < "$COUNTER") + 1 ))"
echo "$BUILD" > "$COUNTER"
VERSION="1.0.0.$BUILD"
PKG="$OUT/SpotiWP_${VERSION}_ARM.appx"
echo "=== SpotiWP $VERSION ==="

# ---------------------------------------------------------------------------
echo "=== 0. phone libraries, WinRT projection ==="
[ -f "$PHONELIB/kernel32.lib" ] || bash "$ROOT/tools/make-phonelib.sh"
if [ ! -f "$PROJ/winrt/base.h" ]; then
  "$CPPWINRT" -in "$(W "$WPK_WINMD")" -out "$(W "$PROJ")"
  python "$(W "$ROOT/tools/fix-projection.py")" "$(W "$PROJ")"
fi

# ---------------------------------------------------------------------------
echo "=== 1. Rust core (librespot) ==="
if [ ! -f "$CORE/third_party/windows-sys-0.61.2/src/.apiset-relinked" ]; then
  bash "$ROOT/tools/prepare-third-party.sh"
fi
( cd "$CORE" && cargo +nightly build --release )
CORE_DLL="$CORE/target/thumbv7a-uwp-windows-msvchf/release/spotifycore.dll"
[ -f "$CORE_DLL" ] || { echo "no spotifycore.dll" >&2; exit 1; }

rm -rf "$STAGE"
mkdir -p "$STAGE" "$OBJ/pages" "$OBJ/audio"

# ---------------------------------------------------------------------------
echo "=== 2. the app (cl.exe, ARM, C++/WinRT over the 8.1 projection) ==="
# cl.exe, not clang-cl: C++/WinRT needs C++ exceptions and clang emits none
# on 32-bit ARM Windows. The C and C++ runtime are static (/MT).
COMMON="WinRtActivation.cpp Log.cpp I18n.cpp Settings.cpp CrashProbe.cpp"
SHELL_SRCS="App.cpp Core.cpp Theme.cpp Shell.cpp
            pages/Rows.cpp pages/ListPage.cpp pages/SearchPage.cpp pages/LibraryPage.cpp
            pages/NowPlayingPage.cpp pages/SettingsPage.cpp pages/LoginPage.cpp
            pages/Tiles.cpp pages/Content.cpp pages/LyricsPage.cpp"
AUDIO_SRCS="audio/AudioTask.cpp audio/AudioHost.cpp audio/AudioOutput.cpp audio/CoreDll.cpp LiveTile.cpp"
DEFS="/D_ARM_ /DWIN32 /D_WIN32 /DNOMINMAX /DUNICODE /D_UNICODE /DWINAPI_FAMILY=WINAPI_FAMILY_PHONE_APP
      /D_WIN32_WINNT=0x0603 /DNTDDI_VERSION=0x06030000"
CXXFLAGS="/nologo /c /std:c++20 /EHsc /GR- /O2 /MT /utf-8 /bigobj /permissive- $DEFS /I$(W "$APP") /I$(W "$PROJ")"
PCH="$(W "$OBJ")\\pch.pch"
compile() {
  local objs=""
  for s in "$@"; do
    local obj="$OBJ/${s%.cpp}.obj"
    echo "    $s" >&2
    "$CL_ARM" $CXXFLAGS "$(W "$APP/$s")" "/Fo:$(W "$obj")" /Yu"pch.h" "/Fp:$PCH" /FI"pch.h" \
      | grep -v "^$(basename "$s")\$" >&2 || true
    [ -f "$obj" ] || { echo "compile failed: $s" >&2; exit 1; }
    objs="$objs $(W "$obj")"
  done
  echo "$objs"
}
rm -f "$OBJ"/*.obj "$OBJ"/pages/*.obj "$OBJ"/audio/*.obj
"$CL_ARM" $CXXFLAGS "$(W "$APP/pch.cpp")" "/Fo:$(W "$OBJ")\\pch.obj" /Yc"pch.h" "/Fp:$PCH" >/dev/null
COMMON_OBJS="$(W "$OBJ")\\pch.obj $(compile $COMMON)"
SHELL_OBJS="$(compile $SHELL_SRCS)"
AUDIO_OBJS="$(compile $AUDIO_SRCS)"

# The libraries, all of them from build/phonelib and the phone SDK: mincore
# (WindowsPhoneCore), kernel32 (the rest the static CRT needs, as api-sets),
# oleaut32 (Get/SetErrorInfo for C++/WinRT's error paths, bound on first
# use). Subsystem 6.2: what an 8.1 phone's loader accepts.
LIBS="mincore.lib kernel32.lib oleaut32.lib /DELAYLOAD:oleaut32.dll delayimp.lib"
LINKFLAGS="/APPCONTAINER /MACHINE:ARM /SUBSYSTEM:WINDOWS,6.02 /OPT:REF,ICF"

echo "=== link SpotifyWP81.exe ==="
"$LLVM_BIN/lld-link.exe" $COMMON_OBJS $SHELL_OBJS "/OUT:$(W "$STAGE")\\SpotifyWP81.exe" \
  /ENTRY:wWinMainCRTStartup $LINKFLAGS "/MAP:$(W "$OBJ")\\SpotifyWP81.map" $LIBS
echo "=== link SpotifyAudio.dll ==="
"$LLVM_BIN/lld-link.exe" $COMMON_OBJS $AUDIO_OBJS "/OUT:$(W "$STAGE")\\SpotifyAudio.dll" /DLL \
  "/DEF:$(W "$APP/audio/SpotifyAudio.def")" $LINKFLAGS "/MAP:$(W "$OBJ")\\SpotifyAudio.map" $LIBS
rm -f "$STAGE"/*.lib "$STAGE"/*.exp
cp "$CORE_DLL" "$STAGE/spotifycore.dll"

# ---------------------------------------------------------------------------
echo "=== 3. PE fix-ups (gecko-w10m's tools), import audit ==="
BINS=("$(W "$STAGE/SpotifyWP81.exe")" "$(W "$STAGE/SpotifyAudio.dll")" "$(W "$STAGE/spotifycore.dll")")
# lld-link's Control Flow Guard metadata is wrong for Thumb-2, and it
# synthesises __imp_ pointers without the Thumb bit.
python "$(W "$ROOT/tools/strip-cfg.py")" "${BINS[@]}" | sed 's/^/    /'
python "$(W "$ROOT/tools/fix-thumb-pointers.py")" "${BINS[@]}" | sed 's/^/    /'
# Every import must resolve on an 8.1 phone (its own System32, from firmware).
python "$(W "$ROOT/tools/audit-imports.py")" "$(W "$STAGE")" "${BINS[@]}" | sed 's/^/    /'
[ "${PIPESTATUS[0]}" = 0 ] || exit 1
for f in SpotifyWP81.exe SpotifyAudio.dll spotifycore.dll; do
  printf '    %-18s %8d bytes\n' "$f" "$(stat -c%s "$STAGE/$f")"
done

# ---------------------------------------------------------------------------
echo "=== 4. stage ==="
mkdir -p "$STAGE/Assets" "$STAGE/Strings"
if [ ! -f "$APP/Assets/Liked.png" ]; then
  python "$(W "$ROOT/tools/assets/make-assets.py")" "$(W "$APP/Assets")"
fi
cp "$APP/Assets/"*.png "$STAGE/Assets/"
# The app's words in every language (I18n.cpp reads them from here).
cp "$APP/Strings/"*.json "$STAGE/Strings/"
# Root certificates an 8.1 phone lacks, which the manifest installs into the
# app's store (windows.certificates).
mkdir -p "$STAGE/Certificates"
cp "$APP/Certificates/"*.cer "$STAGE/Certificates/"

# The manifest: version, publisher (must equal the signing certificate's
# subject).
SIGN_PFX="${SIGN_PFX:-$(dirname "$ROOT")/gecko-w10m/app/GeckoW10m/Gecko.pfx}"
SIGN_PASSWORD="${SIGN_PASSWORD:-}"
PUBLISHER="${PUBLISHER:-CN=Computershik}"
python - "$(W "$APP/Package.appxmanifest")" "$(W "$STAGE/AppxManifest.xml")" "$VERSION" "$PUBLISHER" <<'PYEOF'
import sys
src, dst, version, publisher = sys.argv[1:5]
text = open(src, encoding='utf-8').read()
text = text.replace('@VERSION@', version).replace('@PUBLISHER@', publisher)
open(dst, 'w', encoding='utf-8').write(text)
PYEOF

# resources.pri for the phone (makepri with the phone environment
# extension), from the manifest and the images alone, in a scratch tree.
PRITMP="$OUT/pri"
rm -rf "$PRITMP" && mkdir -p "$PRITMP/Assets"
cp "$STAGE/AppxManifest.xml" "$STAGE/SpotifyWP81.exe" "$PRITMP/" && cp "$STAGE/Assets/"* "$PRITMP/Assets/"
cp -r "$STAGE/Certificates" "$PRITMP/"
MRM_EXT="$WPK/bin/x86/MrmEnvironmentExtDl.dll"
# A tool whose output is noise unless it fails; then it is shown (makepri
# writes UTF-16).
quiet() {
  if ! "$@" >"$OBJ/tool.log" 2>&1; then
    echo "FAILED: $(basename "$1")" >&2
    python -c 'import sys; d = open(sys.argv[1], "rb").read(); print(d.decode("utf-16-le" if d[1:2] == bytes(1) else "utf-8", "replace"))' \
      "$(W "$OBJ/tool.log")" >&2
    exit 1
  fi
}
quiet "$KITS81_BIN/makepri.exe" createconfig /cf "$(W "$OBJ/priconfig.xml")" /dq lang-ru-RU_lang-en-US \
  /ex "$(W "$MRM_EXT")" /o
grep -q 'targetPlatform="WindowsPhone"' "$OBJ/priconfig.xml" || {
  echo "makepri did not make a Windows Phone configuration" >&2; exit 1; }
# One resources.pri for everything: without this makepri splits the scale-140
# and scale-240 images into resources.scale-*.pri files meant for bundles,
# which a plain package's resources.pri then lacks.
python - "$(W "$OBJ/priconfig.xml")" <<'PYEOF'
import re, sys
p = sys.argv[1]
raw = open(p, 'rb').read()
enc = 'utf-16' if raw[:2] in (bytes([255, 254]), bytes([254, 255])) else 'utf-8-sig'
t = raw.decode(enc)
open(p, 'w', encoding=enc).write(re.sub(r'<packaging>.*?</packaging>', '', t, flags=re.S))
PYEOF
quiet "$KITS81_BIN/makepri.exe" new /pr "$(W "$PRITMP")" /cf "$(W "$OBJ/priconfig.xml")" \
  /mn "$(W "$PRITMP/AppxManifest.xml")" /of "$(W "$STAGE/resources.pri")" /ex "$(W "$MRM_EXT")" /o
cp "$STAGE/resources.pri" "$PRITMP/"
# pack2010.py does not validate the manifest; the 8.1 SDK's makeappx does,
# on the small tree (/l: the images exist as scale variants only, which
# resources.pri resolves).
quiet "$KITS81_BIN/makeappx.exe" pack /o /l /d "$(W "$PRITMP")" /p "$(W "$OBJ/manifest-check.appx")"
rm -rf "$PRITMP" "$OBJ/manifest-check.appx"
echo "    staged $(find "$STAGE" -type f | wc -l) files, $(du -sm "$STAGE" | cut -f1) MB"

# ---------------------------------------------------------------------------
echo "=== 5. pack and sign ==="
rm -f "$PKG"
python "$(W "$ROOT/tools/pack2010.py")" "$(W "$STAGE")" "$(W "$PKG")" | sed 's/^/    /'
if [ "$SIGN" = 1 ]; then
  if [ -f "$SIGN_PFX" ]; then
    powershell.exe -NoProfile -ExecutionPolicy Bypass \
      -File "$(W "$ROOT/tools/sign-appx.ps1")" \
      -Package "$(W "$PKG")" -Certificate "$(W "$SIGN_PFX")" \
      -Password "$SIGN_PASSWORD" -SdkBin "$(W "$SDK_BIN")"
    CER="${SIGN_PFX%.pfx}.cer"
    [ -f "$CER" ] && cp "$CER" "$OUT/SpotiWP.cer"
  else
    echo "    WARNING: no signing certificate at $SIGN_PFX -- the package is unsigned" >&2
  fi
fi
echo
echo "PACKAGE: $PKG"
ls -la "$PKG" | awk '{printf "  %.1f MB\n", $5/1048576}'
