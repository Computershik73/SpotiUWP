#!/bin/bash
# Builds SpotiUWP_<version>_ARM.appx for Windows 10 Mobile (32-bit ARM).
#
#   tools/build.sh             both packages under one version number:
#                              SpotiUWP_<version>_ARM.appx and
#                              SpotiUWP-lite_<version>_ARM.appx
#   tools/build.sh full        only the full app, with the Gecko sign-in view
#   tools/build.sh no-gecko    only the lite one (also: lite), without Gecko: a
#                              small package that installs on any phone and
#                              signs in with a device code
#
# Every run takes a new version number; a run that builds both gives it to
# both, so a pair always carries the same one.
#
# Steps, in the order below:
#   1. the Rust core (librespot) -> spotifycore.dll
#   2. the C++/WinRT shell (cl.exe, like gecko-w10m's) -> SpotifyUWP.exe
#   3. the Gecko bootstrap unit (clang-cl, Gecko headers) when Gecko is in
#   4. staging: CRT, assets, manifest, resources.pri, the Gecko payload
#   5. PE fix-ups from gecko-w10m (CFG, Thumb pointers, vcall thunks),
#      api-set forwarder shims for names the phone lacks
#   6. makeappx + signtool
#
# Toolchain and paths: tools/env.sh. Gecko: GECKO_DIST (the packaged engine,
# default C:/rw-obj/dist/firefox) and GECKO_OBJ (its objdir, for headers,
# mozglue.lib and linker maps). The signing certificate: SIGN_PFX (default:
# gecko-w10m's, so a phone that trusts Gecko trusts this too) and
# SIGN_PASSWORD.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tools/env.sh"
# Settings of this machine that do not belong in the repository (the signing
# password, other paths): tools/local.env, read when it is there.
if [ -f "$ROOT/tools/local.env" ]; then source "$ROOT/tools/local.env"; fi

WITH_GECKO=1
JITLESS=0
VARIANTS=both
PASS=()
for arg in "$@"; do
  case "$arg" in
    full) VARIANTS=full ;;
    no-gecko|lite) VARIANTS=lite; WITH_GECKO=0 ;;
    jitless) JITLESS=1; PASS+=(jitless) ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

# The gecko-w10m checkout is expected beside this one.
GECKO_W10M="${GECKO_W10M:-$(dirname "$ROOT")/gecko-w10m}"
GECKO_OBJ="${GECKO_OBJ:-C:/rw-obj}"
if [ -z "${GECKO_DIST:-}" ]; then
  if [ -f "$GECKO_OBJ/dist/firefox/omni.ja" ]; then
    GECKO_DIST="$GECKO_OBJ/dist/firefox"
  else
    GECKO_DIST="$GECKO_OBJ/dist/bin"
  fi
fi
if [ "$WITH_GECKO" = 1 ] && [ ! -f "$GECKO_DIST/xul.dll" ]; then
  echo "WARNING: no Gecko engine at $GECKO_DIST -- building without the sign-in view" >&2
  WITH_GECKO=0
fi

APP="$ROOT/app/SpotifyUWP"

# The fourth field of the version counts builds and never goes back, so every
# package installs over one from an earlier run (gecko-w10m does the same).
# The number is taken here, once, and handed to both packages of a pair.
if [ -n "${SPOTIFYUWP_BUILD:-}" ]; then
  BUILD="$SPOTIFYUWP_BUILD"
else
  COUNTER="$APP/build-number.txt"
  [ -f "$COUNTER" ] || echo 0 > "$COUNTER"
  BUILD="$(( $(tr -cd '0-9' < "$COUNTER") + 1 ))"
  echo "$BUILD" > "$COUNTER"
fi
if [ "$VARIANTS" = both ]; then
  if [ "$WITH_GECKO" = 1 ]; then
    SPOTIFYUWP_BUILD="$BUILD" bash "$0" full ${PASS[@]+"${PASS[@]}"}
  fi
  SPOTIFYUWP_BUILD="$BUILD" bash "$0" lite ${PASS[@]+"${PASS[@]}"}
  exit 0
fi

OUT="$ROOT/build"
STAGE="$OUT/stage"
OBJ="$OUT/obj"
CORE="$ROOT/core"
PY() { python "$@"; }
W() { cygpath -w "$1"; }

# ---------------------------------------------------------------------------
echo "=== 1. Rust core (librespot) ==="
if [ ! -f "$CORE/third_party/windows-sys-0.61.2/src/.apiset-relinked" ]; then
  bash "$ROOT/tools/prepare-third-party.sh"
fi
( cd "$CORE" && cargo +nightly build --release )
CORE_DLL="$CORE/target/thumbv7a-uwp-windows-msvchf/release/spotifycore.dll"
[ -f "$CORE_DLL" ] || { echo "no spotifycore.dll" >&2; exit 1; }

# ---------------------------------------------------------------------------
VERSION="1.0.0.$BUILD"
VARIANT=""
[ "$WITH_GECKO" = 0 ] && VARIANT="-lite"
PKG="$OUT/SpotiUWP${VARIANT}_${VERSION}_ARM.appx"
echo "=== version $VERSION, Gecko sign-in view: $([ $WITH_GECKO = 1 ] && echo yes || echo no) ==="

rm -rf "$STAGE"
mkdir -p "$STAGE" "$OBJ"

# ---------------------------------------------------------------------------
echo "=== 2. shell (cl.exe, ARM, C++/WinRT) ==="
# cl.exe, not clang-cl: C++/WinRT needs C++ exceptions and clang emits none
# on 32-bit ARM Windows. Static CRT, exactly as gecko-w10m's shell.
SRCS="App.cpp Log.cpp CrashProbe.cpp LiveTile.cpp I18n.cpp Core.cpp AudioOutput.cpp Theme.cpp Settings.cpp Shell.cpp
      pages/Rows.cpp pages/ListPage.cpp pages/SearchPage.cpp pages/LibraryPage.cpp
      pages/NowPlayingPage.cpp pages/SettingsPage.cpp pages/LoginPage.cpp
      pages/Tiles.cpp pages/Content.cpp pages/LyricsPage.cpp
      webview/SignInView.cpp"
DEFS="/D_ARM_ /DWIN32 /D_WIN32 /DNOMINMAX /DUNICODE /D_UNICODE /DWINAPI_FAMILY=WINAPI_FAMILY_APP"
if [ "$WITH_GECKO" = 1 ]; then
  SRCS="$SRCS webview/EngineView.cpp webview/GeckoRuntimeHost.cpp"
else
  DEFS="$DEFS /DSPOTIFY_NO_GECKO"
fi
CXXFLAGS="/nologo /c /std:c++20 /EHsc /GR- /O2 /utf-8 /bigobj /permissive- $DEFS /I$(W "$APP")"
PCH="$(W "$OBJ")\\pch.pch"
"$CL_ARM" $CXXFLAGS "$(W "$APP/pch.cpp")" "/Fo:$(W "$OBJ")\\pch.obj" /Yc"pch.h" "/Fp:$PCH"
OBJS="$(W "$OBJ")\\pch.obj"
for s in $SRCS; do
  name="$(echo "$s" | tr '/' '_' | sed 's/\.cpp$/.obj/')"
  echo "    $s"
  "$CL_ARM" $CXXFLAGS "$(W "$APP/$s")" "/Fo:$(W "$OBJ")\\$name" /Yu"pch.h" "/Fp:$PCH" /FI"pch.h"
  OBJS="$OBJS $(W "$OBJ")\\$name"
done

LINK_EXTRA=""
if [ "$WITH_GECKO" = 1 ]; then
  echo "=== 3. Gecko bootstrap (clang-cl, ARM) ==="
  # The one unit that includes Gecko headers, so it is clang's -- with
  # exceptions off, as Gecko is built. It meets the cl.exe half of the shell
  # at the plain C boundary of gecko_bootstrap.h. See gecko-w10m's
  # tools/build-appx.sh.
  "$LLVM_BIN/clang-cl.exe" --target=thumbv7-windows-msvc /nologo /c \
    "$(W "$APP/webview/gecko_bootstrap.cpp")" \
    "/Fo:$(W "$OBJ")\\gecko_bootstrap.obj" \
    /std:c++20 /EHs-c- /GR- /O2 /utf-8 -FIgecko_w10m_arm_intrin.h \
    /DWIN32 /D_WIN32 /DNOMINMAX /DUNICODE /D_UNICODE \
    /DWINAPI_FAMILY=WINAPI_FAMILY_DESKTOP_APP /DXP_WIN /DGECKO_W10M=1 \
    "/I$(W "$GECKO_OBJ/dist/include")" \
    "/I$(W "$GECKO_W10M/engine/firefox/toolkit/components/startup")"
  OBJS="$OBJS $(W "$OBJ")\\gecko_bootstrap.obj"
  # mozglue supplies Gecko's allocator to the bootstrap unit. Delay-loaded, so
  # the shell starts even where the engine cannot.
  LINK_EXTRA="/LIBPATH:$(W "$GECKO_OBJ/dist/lib") mozglue.lib /DELAYLOAD:mozglue.dll"

  echo "=== compat stub: ktmw32.dll ==="
  "$CL_ARM" /nologo /c "$(W "$APP/webview/compat/ktmw32.c")" \
    "/Fo:$(W "$OBJ")\\ktmw32.obj" /O2 /MT /GS- \
    /D_ARM_ /DWIN32 /D_WIN32 /DWINAPI_FAMILY=WINAPI_FAMILY_DESKTOP_APP
  "$LLVM_BIN/lld-link.exe" "$(W "$OBJ")\\ktmw32.obj" /DLL /APPCONTAINER \
    /MACHINE:ARM /NODEFAULTLIB /ENTRY:DllMain \
    "/DEF:$(W "$APP/webview/compat/ktmw32.def")" \
    "/OUT:$(W "$STAGE")\\ktmw32.dll" kernel32.lib
fi

echo "=== link SpotifyUWP.exe ==="
# oleaut32 is reached by C++/WinRT on error paths only, and older phones do
# not carry it: delay-loaded, as in gecko-w10m's shell. OneCoreUap.lib after
# WindowsApp.lib supplies Get/SetErrorInfo, which some SDKs' WindowsApp.lib
# lacks.
"$LLVM_BIN/lld-link.exe" $OBJS "/OUT:$(W "$STAGE")\\SpotifyUWP.exe" /APPCONTAINER \
  /SUBSYSTEM:WINDOWS,10.0 /ENTRY:wWinMainCRTStartup /MACHINE:ARM \
  "/MAP:$(W "$OBJ")\\SpotifyUWP.map" \
  $LINK_EXTRA WindowsApp.lib OneCoreUap.lib /DELAYLOAD:oleaut32.dll delayimp.lib
echo "    $(stat -c%s "$STAGE/SpotifyUWP.exe") bytes"

# ---------------------------------------------------------------------------
echo "=== 4. stage ==="
cp "$CORE_DLL" "$STAGE/spotifycore.dll"
# rustc adds lib/arm/store to the library path for uwp targets, so the core
# imports vcruntime140_app.dll. The package carries that runtime under the
# plain name (below), so the import is renamed in place, same length.
PY - "$(W "$STAGE/spotifycore.dll")" <<'PYEOF'
import re, sys
p = sys.argv[1]
d = open(p, 'rb').read()
pat = re.compile(rb'vcruntime140_app[.]dll', re.IGNORECASE)
n = len(pat.findall(d))
out = pat.sub(lambda m: b'vcruntime140.dll' + bytes(4), d)
assert len(out) == len(d)
open(p, 'wb').write(out)
print('    spotifycore.dll: %d vcruntime import name(s) made plain' % n)
PYEOF

# The C runtime: the UWP (app-container) build out of the VCLibs framework
# package, under the plain names -- gecko-w10m's arrangement, which a phone
# without the framework package installed also runs.
VCLIBS="C:/Program Files (x86)/Microsoft SDKs/Windows Kits/10/ExtensionSDKs/Microsoft.VCLibs/14.0/Appx/Retail/ARM/Microsoft.VCLibs.arm.14.00.appx"
[ -f "$VCLIBS" ] || { echo "VCLibs ARM package not found: $VCLIBS" >&2; exit 1; }
CRTTMP="$OUT/crt"
rm -rf "$CRTTMP" && mkdir -p "$CRTTMP"
powershell.exe -NoProfile -Command "
  Add-Type -AssemblyName System.IO.Compression.FileSystem;
  \$zip = [System.IO.Compression.ZipFile]::OpenRead('$(W "$VCLIBS")');
  \$zip.Entries | Where-Object { \$_.Name -like '*.dll' } | ForEach-Object {
    [System.IO.Compression.ZipFileExtensions]::ExtractToFile(\$_,
      (Join-Path '$(W "$CRTTMP")' \$_.Name), \$true) };
  \$zip.Dispose()" >/dev/null
cp "$CRTTMP/vcruntime140_app.dll" "$STAGE/vcruntime140.dll"
cp "$CRTTMP/msvcp140_app.dll" "$STAGE/msvcp140.dll"
PY - "$(W "$STAGE/msvcp140.dll")" <<'PYEOF'
import re, sys
p = sys.argv[1]
d = open(p, 'rb').read()
pat = re.compile(rb'vcruntime140_app[.]dll', re.IGNORECASE)
out = pat.sub(lambda m: b'vcruntime140.dll' + bytes(4), d)
assert len(out) == len(d)
open(p, 'wb').write(out)
PYEOF
rm -rf "$CRTTMP"

mkdir -p "$STAGE/Assets"
if [ ! -f "$APP/Assets/Liked.png" ]; then
  PY "$(W "$ROOT/tools/assets/make-assets.py")" "$(W "$APP/Assets")"
fi
cp "$APP/Assets/"*.png "$STAGE/Assets/"
# The app's words in every language (I18n.cpp reads them from here).
mkdir -p "$STAGE/Strings"
cp "$APP/Strings/"*.json "$STAGE/Strings/"

# The manifest: version, publisher (must equal the signing certificate's
# subject), and the restricted capability Gecko's JIT needs.
SIGN_PFX="${SIGN_PFX:-$GECKO_W10M/app/GeckoW10m/Gecko.pfx}"
SIGN_PASSWORD="${SIGN_PASSWORD:-}"
PUBLISHER="${PUBLISHER:-CN=Computershik}"
RESTRICTED=""
if [ "$WITH_GECKO" = 1 ] && [ "$JITLESS" = 0 ]; then
  RESTRICTED='    <rescap:Capability Name="codeGeneration" />'
fi
PY - "$(W "$APP/Package.appxmanifest")" "$(W "$STAGE/AppxManifest.xml")" \
     "$VERSION" "$PUBLISHER" "$RESTRICTED" <<'PYEOF'
import sys
src, dst, version, publisher, restricted = sys.argv[1:6]
text = open(src, encoding='utf-8').read()
text = text.replace('@VERSION@', version).replace('@PUBLISHER@', publisher)
text = text.replace('@RESTRICTED@', restricted)
open(dst, 'w', encoding='utf-8').write(text)
PYEOF

# resources.pri, from the manifest and the assets alone (in a scratch tree,
# so makepri does not index the engine).
PRITMP="$OUT/pri"
rm -rf "$PRITMP" && mkdir -p "$PRITMP/Assets"
cp "$STAGE/AppxManifest.xml" "$PRITMP/" && cp "$STAGE/Assets/"* "$PRITMP/Assets/"
"$SDK_BIN/makepri.exe" createconfig /cf "$(W "$PRITMP/priconfig.xml")" /dq ru-RU_en-US /pv 10.0.0 /o >/dev/null
# One resources.pri for everything: without this makepri splits the scale-200
# images into a resources.scale-200.pri meant for bundles.
PY - "$(W "$PRITMP/priconfig.xml")" <<'PYEOF'
import re, sys
p = sys.argv[1]
t = open(p, encoding='utf-8').read()
open(p, 'w', encoding='utf-8').write(re.sub(r'<packaging>.*?</packaging>', '', t, flags=re.S))
PYEOF
"$SDK_BIN/makepri.exe" new /pr "$(W "$PRITMP")" /cf "$(W "$PRITMP/priconfig.xml")" \
  /mn "$(W "$PRITMP/AppxManifest.xml")" /of "$(W "$STAGE/resources.pri")" /o >/dev/null
rm -rf "$PRITMP"

if [ "$WITH_GECKO" = 1 ]; then
  echo "=== the Gecko engine, from $GECKO_DIST ==="
  cp -r "$GECKO_DIST/." "$STAGE/"
  # resource:/// and chrome://browser/ resolve against the directory of the
  # application.ini XRE_main is given, which for the browser is browser/.
  if [ -f "$STAGE/application.ini" ] && [ -d "$STAGE/browser" ]; then
    cp "$STAGE/application.ini" "$STAGE/browser/application.ini"
  fi
  mkdir -p "$STAGE/browser/defaults/preferences"
  cp "$APP/webview/gecko/00-spotify.js" "$STAGE/browser/defaults/preferences/00-spotify.js"
  if [ "$JITLESS" = 1 ]; then
    # No executable memory at all: SpiderMonkey interprets. Slower, but the
    # package then needs no codeGeneration capability.
    echo 'pref("javascript.options.jitless", true);' >> "$STAGE/browser/defaults/preferences/00-spotify.js"
  fi
  # Autoconfig reads its script from the GRE directory, the package root.
  cp "$APP/webview/gecko/spotify-signin.js" "$STAGE/spotify-signin.js"
  # The browser's own start pages and distribution files are not wanted.
  rm -rf "$STAGE/browser/distribution" "$STAGE/seed"
fi
find "$STAGE" -name "*.pdb" -delete 2>/dev/null || true

# ---------------------------------------------------------------------------
echo "=== 5. PE fix-ups (gecko-w10m's tools) ==="
fixups=()
while IFS= read -r f; do fixups+=("$(W "$f")"); done < <(
  find "$STAGE" -maxdepth 3 \( -name '*.dll' -o -name '*.exe' \) \
    ! -name 'vcruntime140.dll' ! -name 'msvcp140.dll' ! -name 'api-ms-win-*' ! -name 'ext-ms-win-*')
# lld-link's Control Flow Guard metadata is wrong for Thumb-2, and it
# synthesises __imp_ pointers without the Thumb bit. Both are fixed for every
# module linked here; the CRT is Microsoft's and is left alone.
PY "$(W "$ROOT/tools/strip-cfg.py")" "${fixups[@]}" | sed 's/^/    /'
PY "$(W "$ROOT/tools/fix-thumb-pointers.py")" "${fixups[@]}" | sed 's/^/    /'
if [ "$WITH_GECKO" = 1 ]; then
  # clang's ARM32 virtual-call thunks clobber r1; the linker maps find them.
  if [ -f "$GECKO_OBJ/toolkit/library/build/xul.map" ]; then
    PY "$(W "$ROOT/tools/patch-vcall-thunks.py")" "$(W "$STAGE/xul.dll")" \
       "$(W "$GECKO_OBJ/toolkit/library/build/xul.map")" | sed 's/^/    /'
  else
    echo "    WARNING: no xul.map -- xul.dll's virtual-call thunks stay broken" >&2
  fi
  for angle in libGLESv2 libEGL; do
    map="$GECKO_OBJ/third_party/angle/${angle}_gn/${angle}.map"
    [ -f "$map" ] && [ -f "$STAGE/${angle}.dll" ] && \
      PY "$(W "$ROOT/tools/patch-vcall-thunks.py")" "$(W "$STAGE/${angle}.dll")" "$(W "$map")" | sed 's/^/    /'
  done
fi

echo "=== api-set forwarder shims ==="
# For every api-set a binary imports that an older phone's schema may not
# know, a forwarder DLL of that name (see tools/gen-apiset-shims.py).
PY "$(W "$ROOT/tools/gen-apiset-shims.py")" "$(W "$STAGE")" "$(W "$OUT/shims")" \
   "$CL_ARM" "$(W "$LLVM_BIN/lld-link.exe")" "$(W "$WINSDK/Lib/$WINSDK_LIB/um/arm")"

echo "    staged $(find "$STAGE" -type f | wc -l) files, $(du -sm "$STAGE" | cut -f1) MB"

# ---------------------------------------------------------------------------
echo "=== 6. pack and sign ==="
rm -f "$PKG"
"$SDK_BIN/makeappx.exe" pack /d "$(W "$STAGE")" /p "$(W "$PKG")" /o /nv >/dev/null
if [ -f "$SIGN_PFX" ]; then
  powershell.exe -NoProfile -ExecutionPolicy Bypass \
    -File "$(W "$ROOT/tools/sign-appx.ps1")" \
    -Package "$(W "$PKG")" -Certificate "$(W "$SIGN_PFX")" \
    -Password "$SIGN_PASSWORD" -SdkBin "$(W "$SDK_BIN")"
  CER="${SIGN_PFX%.pfx}.cer"
  [ -f "$CER" ] && cp "$CER" "$OUT/SpotifyUWP.cer"
else
  echo "    WARNING: no signing certificate at $SIGN_PFX -- the package is unsigned" >&2
fi
echo
echo "PACKAGE: $PKG"
ls -la "$PKG" | awk '{printf "  %.1f MB\n", $5/1048576}'
