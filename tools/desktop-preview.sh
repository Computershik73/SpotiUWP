#!/bin/bash
# Builds the app for x64 and registers it on this PC, to try the screens, the
# audio task and the core without a phone. Needs Windows developer mode.
#
#   tools/desktop-preview.sh           build and register
#   tools/desktop-preview.sh remove    unregister
#
# The same code as the phone build -- the same C++/WinRT projection of
# Windows Phone 8.1's metadata, the same split into the app and its
# background audio task -- compiled for x64 and linked against the desktop's
# libraries. Phone-only APIs (the Back key, the status bar) are simply absent
# here; everything they guard is in a try. Logs: LocalState of the package
# SpotiWP-Preview (spotify.log, audio.log, spotifycore.log). It connects
# directly unless a proxy is set in its settings: the PC's system proxy may
# be a local one, which an app container cannot reach.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tools/env.sh"
W() { cygpath -w "$1"; }

if [ "${1:-}" = "remove" ]; then
  powershell.exe -NoProfile -Command "Get-AppxPackage -Name SpotiWP-Preview | Remove-AppxPackage"
  exit 0
fi

APP="$ROOT/app/SpotifyWP81"
OUT="$ROOT/build/desktop"
STAGE="$OUT/stage"
OBJ="$OUT/obj"
PROJ="$ROOT/build/winrt81"
rm -rf "$STAGE" && mkdir -p "$STAGE" "$OBJ/pages" "$OBJ/audio"

if [ ! -f "$PROJ/winrt/base.h" ]; then
  "$CPPWINRT" -in "$(W "$WPK_WINMD")" -out "$(W "$PROJ")"
  python "$(W "$ROOT/tools/fix-projection.py")" "$(W "$PROJ")"
fi

echo "=== core (x64) ==="
( cd "$ROOT/core" && cargo +nightly build --release --target x86_64-pc-windows-msvc )
cp "$ROOT/core/target/x86_64-pc-windows-msvc/release/spotifycore.dll" "$STAGE/"

echo "=== app and audio task (x64) ==="
CL64="$VS_TOOLS/bin/Hostx64/x64/cl.exe"
export LIB="$VS_TOOLS/lib/x64;$WINSDK/Lib/10.0.22621.0/ucrt/x64;$WINSDK/Lib/10.0.22621.0/um/x64"
# SPOTIFY_DESKTOP_PREVIEW: no proxy by default (Settings.cpp).
DEFS="/DWIN32 /D_WIN32 /DNOMINMAX /DUNICODE /D_UNICODE /DWINAPI_FAMILY=WINAPI_FAMILY_PHONE_APP
      /D_WIN32_WINNT=0x0603 /DNTDDI_VERSION=0x06030000 /DSPOTIFY_DESKTOP_PREVIEW"
CXXFLAGS="/nologo /c /std:c++20 /EHsc /GR- /O2 /MT /utf-8 /bigobj /permissive- $DEFS /I$(W "$APP") /I$(W "$PROJ")"
COMMON="WinRtActivation.cpp Log.cpp I18n.cpp Settings.cpp CrashProbe.cpp"
SHELL_SRCS="App.cpp Core.cpp Theme.cpp Shell.cpp
            pages/Rows.cpp pages/ListPage.cpp pages/SearchPage.cpp pages/LibraryPage.cpp
            pages/NowPlayingPage.cpp pages/SettingsPage.cpp pages/LoginPage.cpp
            pages/Tiles.cpp pages/Content.cpp pages/LyricsPage.cpp"
AUDIO_SRCS="audio/AudioTask.cpp audio/AudioHost.cpp audio/AudioOutput.cpp audio/CoreDll.cpp LiveTile.cpp"
PCH="$(W "$OBJ")\\pch.pch"
compile() {
  local objs=""
  for s in "$@"; do
    local obj="$OBJ/${s%.cpp}.obj"
    "$CL64" $CXXFLAGS "$(W "$APP/$s")" "/Fo:$(W "$obj")" /Yu"pch.h" "/Fp:$PCH" /FI"pch.h" \
      | grep -v "^$(basename "$s")\$" >&2 || true
    [ -f "$obj" ] || { echo "compile failed: $s" >&2; exit 1; }
    objs="$objs $(W "$obj")"
  done
  echo "$objs"
}
rm -f "$OBJ"/*.obj "$OBJ"/pages/*.obj "$OBJ"/audio/*.obj
"$CL64" $CXXFLAGS "$(W "$APP/pch.cpp")" "/Fo:$(W "$OBJ")\\pch.obj" /Yc"pch.h" "/Fp:$PCH" >/dev/null
COMMON_OBJS="$(W "$OBJ")\\pch.obj $(compile $COMMON)"
SHELL_OBJS="$(compile $SHELL_SRCS)"
AUDIO_OBJS="$(compile $AUDIO_SRCS)"
"$LLVM_BIN/lld-link.exe" $COMMON_OBJS $SHELL_OBJS "/OUT:$(W "$STAGE")\\SpotifyWP81.exe" /APPCONTAINER \
  /SUBSYSTEM:WINDOWS /MACHINE:X64 /ENTRY:wWinMainCRTStartup WindowsApp.lib
"$LLVM_BIN/lld-link.exe" $COMMON_OBJS $AUDIO_OBJS "/OUT:$(W "$STAGE")\\SpotifyAudio.dll" /DLL /APPCONTAINER \
  /SUBSYSTEM:WINDOWS /MACHINE:X64 "/DEF:$(W "$APP/audio/SpotifyAudio.def")" WindowsApp.lib
rm -f "$STAGE"/*.lib "$STAGE"/*.exp

echo "=== stage ==="
mkdir -p "$STAGE/Assets" "$STAGE/Strings"
cp "$APP/Assets/"*.png "$STAGE/Assets/"
cp "$APP/Strings/"*.json "$STAGE/Strings/"
python - "$(W "$ROOT/tools/desktop/AppxManifest.xml")" "$(W "$STAGE/AppxManifest.xml")" <<'PYEOF'
import datetime, sys
src, dst = sys.argv[1:3]
# A version that only grows: Windows refuses to re-register the same version
# with a changed manifest (0x80073CFB), and removing the registration first
# would delete LocalState -- the stored sign-in with it.
now = datetime.datetime.now()
version = '1.0.%d.%d' % ((now.date() - datetime.date(2026, 1, 1)).days, now.hour * 60 + now.minute)
open(dst, 'w', encoding='utf-8').write(open(src, encoding='utf-8').read().replace('@VERSION@', version))
PYEOF
PRITMP="$OUT/pri"
rm -rf "$PRITMP" && mkdir -p "$PRITMP/Assets"
cp "$STAGE/AppxManifest.xml" "$PRITMP/" && cp "$STAGE/Assets/"* "$PRITMP/Assets/"
"$SDK_BIN/makepri.exe" createconfig /cf "$(W "$PRITMP/priconfig.xml")" /dq ru-RU_en-US /pv 10.0.0 /o >/dev/null
python - "$(W "$PRITMP/priconfig.xml")" <<'PYEOF'
import re, sys
p = sys.argv[1]
t = open(p, encoding='utf-8').read()
open(p, 'w', encoding='utf-8').write(re.sub(r'<packaging>.*?</packaging>', '', t, flags=re.S))
PYEOF
"$SDK_BIN/makepri.exe" new /pr "$(W "$PRITMP")" /cf "$(W "$PRITMP/priconfig.xml")" \
  /mn "$(W "$PRITMP/AppxManifest.xml")" /of "$(W "$STAGE/resources.pri")" /o >/dev/null

# The app runs in an app container, which reads the package only through
# ALL APPLICATION PACKAGES (S-1-15-2-1); a fresh stage does not always
# inherit that.
icacls "$(W "$STAGE")" /grant "*S-1-15-2-1:(OI)(CI)RX" /T /Q >/dev/null
echo "=== register ==="
powershell.exe -NoProfile -Command "Add-AppxPackage -Register '$(W "$STAGE/AppxManifest.xml")' -ForceApplicationShutdown"
FAMILY="$(powershell.exe -NoProfile -Command "(Get-AppxPackage -Name SpotiWP-Preview).PackageFamilyName" | tr -d '\r')"
echo "registered as $FAMILY"
echo "start it:  explorer.exe shell:AppsFolder\\$FAMILY!App"
echo "logs:      $LOCALAPPDATA\\Packages\\$FAMILY\\LocalState"
