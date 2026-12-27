// SignInView.h -- a minimal web view for signing in to Spotify, made of the
// Gecko engine from gecko-w10m.
//
// Windows 10 Mobile's own WebView is EdgeHTML 15, which accounts.spotify.com
// no longer supports. So the sign-in page runs in Gecko, hosted the way
// gecko-w10m hosts it (headless, frames painted into the shell), with the
// browser's own chrome hidden: what is left is just the page, under a bar
// with a close button.
//
// The page ends by redirecting to http://127.0.0.1:8898/login?code=... . A
// chrome script shipped with this app (gecko/spotify-signin.js) stops that
// request before it is made and hands the URL to the shell over the engine's
// chrome-to-shell bridge; the shell gives it to the core, which exchanges
// the code for a token (core/src/auth.rs).
//
// Gecko cannot be shut down inside a running process (it ends the process
// when it quits), so after the first sign-in it stays loaded but idle, on
// about:blank, until the app is closed.
#pragma once

#include <functional>
#include <string>

namespace spotify::webview {

// Whether the package carries the engine (xul.dll). Builds made without it
// sign in with the device code only.
bool Available();

// Shows the view and opens `url` in it. `done` runs on the UI thread with
// cancelled = true if the user closed the view, false once the redirect
// arrived and was handed to the core.
void SignIn(std::wstring const& url, std::function<void(bool cancelled)> done);

}  // namespace spotify::webview
