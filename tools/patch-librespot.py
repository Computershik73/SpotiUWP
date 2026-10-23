"""Patches the copy of librespot in core/third_party/librespot.

librespot 0.8 calls std::process::exit(1) the moment the access point says
the account is not Premium ("TODO: logout instead of exiting"). In an app
that is a crash straight after sign-in with no word of why; the copy only
logs it, and the core tells the shell (state.rs, "not_premium").

Usage: patch-librespot.py <librespot copy>
"""
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
session = root / "core" / "src" / "session.rs"
text = session.read_text(encoding="utf-8")

EXIT = """                // TODO: logout instead of exiting
                exit(1);
"""
KEPT = """                // SpotifyUWP: the process goes on; the app tells the user.
"""
IMPORT = "    process::exit,\n"

if KEPT in text:
    print("librespot: already patched")
    sys.exit(0)
if EXIT not in text or IMPORT not in text:
    sys.exit("librespot: session.rs has changed, check_catalogue not found")
text = text.replace(EXIT, KEPT).replace(IMPORT, "")
session.write_text(text, encoding="utf-8", newline="\n")
print("librespot: exit on non-Premium accounts removed")
