"""Makes the C++/WinRT projection of Windows Phone 8.1's Windows.winmd compile.

cppwinrt projects any metadata, but appends hand-written helpers to a few
namespaces that assume the Windows 10 types next to them:
`deferrable_event_args` (Windows::Foundation::Deferral) in Windows.Foundation.h
and the DispatcherQueue awaiters in Windows.System.h. An 8.1 phone has neither
type, so those helper blocks -- each a whole `WINRT_EXPORT namespace winrt
{ ... }` -- are taken out. Nothing in this app uses them.

Usage: fix-projection.py <projection dir (the one holding winrt/)>
"""
import os
import sys

REMOVE = [
    ("Windows.Foundation.h", "struct deferrable_event_args"),
    ("Windows.System.h", "Windows::System::DispatcherQueue const& dispatcher"),
]
OPEN = "WINRT_EXPORT namespace winrt\n{"


def drop_block(text, marker):
    at = text.find(marker)
    if at < 0:
        return text, False
    start = text.rfind(OPEN, 0, at)
    assert start >= 0, marker
    depth = 0
    i = start + len(OPEN) - 1
    while True:
        c = text[i]
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                break
        i += 1
    return text[:start] + text[i + 1:], True


def main():
    root = os.path.join(sys.argv[1], "winrt")
    for name, marker in REMOVE:
        path = os.path.join(root, name)
        text = open(path, encoding="utf-8", newline="").read().replace("\r\n", "\n")
        text, done = drop_block(text, marker)
        if done:
            open(path, "w", encoding="utf-8", newline="\n").write(text)
            print("projection: %s: Windows 10 helper removed" % name)


if __name__ == "__main__":
    main()
