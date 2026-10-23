#!/bin/bash
# Builds the app for x64 and registers it on this PC, to try the interface
# and the core without a phone. Needs Windows developer mode.
#
#   tools/desktop-preview.sh           build and register
#   tools/desktop-preview.sh remove    unregister
#
# It is the same code as the phone build, compiled for x64 against the
# desktop libraries, without Gecko (the engine here is an ARM32 build) --
# so sign-in is by device code. Audio, Spotify Connect and the Web API
# screens all work as on the phone.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tools/env.sh"
W() { cygpath -w "$1"; }

if [ "${1:-}" = "remove" ]; then
  powershell.exe -NoProfile -Command "Get-AppxPackage -Name SpotifyUWP | Remove-AppxPackage"
  exit 0
fi

APP="$ROOT/app/SpotifyUWP"
OUT="$ROOT/build/desktop"
STAGE="$OUT/stage"
OBJ="$OUT/obj"
rm -rf "$STAGE" && mkdir -p "$STAGE" "$OBJ"

echo "=== core (x64) ==="
( cd "$ROOT/core" && cargo +nightly build --release --target x86_64-pc-windows-msvc )
cp "$ROOT/core/target/x86_64-pc-windows-msvc/release/spotifycore.dll" "$STAGE/"

echo "=== shell (x64) ==="
CL64="$VS_TOOLS/bin/Hostx64/x64/cl.exe"
LINK64="$VS_TOOLS/bin/Hostx64/x64/link.exe"
export LIB="$VS_TOOLS/lib/x64;$WINSDK/Lib/$WINSDK_LIB_NEW/ucrt/x64;$WINSDK/Lib/$WINSDK_LIB_NEW/um/x64"
DEFS="/DWIN32 /D_WIN32 /DNOMINMAX /DUNICODE /D_UNICODE /DWINAPI_FAMILY=WINAPI_FAMILY_APP /DSPOTIFY_NO_GECKO"
CXXFLAGS="/nologo /c /std:c++20 /EHsc /GR- /O2 /utf-8 /bigobj /permissive- $DEFS /I$(W "$APP")"
SRCS="App.cpp Log.cpp CrashProbe.cpp LiveTile.cpp I18n.cpp Core.cpp AudioOutput.cpp Theme.cpp Settings.cpp Shell.cpp
      pages/Rows.cpp pages/ListPage.cpp pages/SearchPage.cpp pages/LibraryPage.cpp
      pages/NowPlayingPage.cpp pages/SettingsPage.cpp pages/LoginPage.cpp
      pages/Tiles.cpp pages/Content.cpp pages/LyricsPage.cpp
      webview/SignInView.cpp"
PCH="$(W "$OBJ")\\pch.pch"
"$CL64" $CXXFLAGS "$(W "$APP/pch.cpp")" "/Fo:$(W "$OBJ")\\pch.obj" /Yc"pch.h" "/Fp:$PCH"
OBJS="$(W "$OBJ")\\pch.obj"
for s in $SRCS; do
  name="$(echo "$s" | tr '/' '_' | sed 's/\.cpp$/.obj/')"
  "$CL64" $CXXFLAGS "$(W "$APP/$s")" "/Fo:$(W "$OBJ")\\$name" /Yu"pch.h" "/Fp:$PCH" /FI"pch.h" | grep -E "error|: warning C4(003|700|715)" || true
  OBJS="$OBJS $(W "$OBJ")\\$name"
done
"$LINK64" /nologo $OBJS "/OUT:$(W "$STAGE")\\SpotifyUWP.exe" /APPCONTAINER \
  /SUBSYSTEM:WINDOWS /MACHINE:X64 WindowsApp.lib

echo "=== stage ==="
mkdir -p "$STAGE/Assets"
cp "$APP/Assets/"*.png "$STAGE/Assets/"
# The app's words in every language (I18n.cpp reads them from here).
mkdir -p "$STAGE/Strings"
cp "$APP/Strings/"*.json "$STAGE/Strings/"
python - "$(W "$APP/Package.appxmanifest")" "$(W "$STAGE/AppxManifest.xml")" <<'PYEOF'
import sys
src, dst = sys.argv[1:3]
t = open(src, encoding='utf-8').read()
# A version that only grows: Windows refuses to re-register the same version
# with a changed manifest (0x80073CFB), and removing the registration first
# would delete LocalState -- the stored sign-in with it.
import datetime
now = datetime.datetime.now()
days = (now.date() - datetime.date(2026, 1, 1)).days
version = '1.0.%d.%d' % (days, now.hour * 60 + now.minute)
t = t.replace('@VERSION@', version).replace('@PUBLISHER@', 'CN=SpotifyUWP-Preview')
t = t.replace('@RESTRICTED@', '').replace('ProcessorArchitecture="arm"', 'ProcessorArchitecture="x64"')
open(dst, 'w', encoding='utf-8').write(t)
PYEOF
PRITMP="$OUT/pri"
rm -rf "$PRITMP" && mkdir -p "$PRITMP/Assets"
cp "$STAGE/AppxManifest.xml" "$PRITMP/" && cp "$STAGE/Assets/"* "$PRITMP/Assets/"
"$SDK_BIN/makepri.exe" createconfig /cf "$(W "$PRITMP/priconfig.xml")" /dq ru-RU_en-US /pv 10.0.0 /o >/dev/null
"$SDK_BIN/makepri.exe" new /pr "$(W "$PRITMP")" /cf "$(W "$PRITMP/priconfig.xml")" \
  /mn "$(W "$PRITMP/AppxManifest.xml")" /of "$(W "$STAGE/resources.pri")" /o >/dev/null

# The app runs in an app container, which reads the package only through
# ALL APPLICATION PACKAGES (S-1-15-2-1). A stage made afresh does not always
# inherit that, and then LoadPackagedLibrary answers 126 for spotifycore.dll.
icacls "$(W "$STAGE")" /grant "*S-1-15-2-1:(OI)(CI)RX" /T /Q >/dev/null
echo "=== register ==="
# Re-registered in place: removing the package first would delete its
# LocalState, and with it the stored sign-in.
powershell.exe -NoProfile -Command "Add-AppxPackage -Register '$(W "$STAGE/AppxManifest.xml")' -ForceApplicationShutdown"
FAMILY="$(powershell.exe -NoProfile -Command "(Get-AppxPackage -Name SpotifyUWP).PackageFamilyName" | tr -d '\r')"
echo "registered as $FAMILY"
echo "start it:  explorer.exe shell:AppsFolder\\$FAMILY!App"
