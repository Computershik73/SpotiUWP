// Protocol.h -- what the app and its audio task say to each other.
//
// On Windows Phone 8.1 music plays on with the screen off only from a
// background audio task, and that task runs in a process of its own
// (Windows.Media.BackgroundPlayback.exe), not the app's. librespot lives
// there, with the player: the Spotify session, Connect and every request the
// screens make. The app (the foreground) is only the screens, and the two
// talk through BackgroundMediaPlayer's messages, each a ValueSet:
//
//   app -> task   {op, id?, a?, b?, n?}       one call into the core
//   task -> app   {ev, id, json}              one event out of it
//
// The events are the core's own (kind, request id, JSON payload; see
// core/include/spotifycore.h) plus a few of the task's, below. The task
// remembers the last of each playback event and sends them again to an app
// that says "hello", so a screen opened while music plays shows it at once.
#pragma once

namespace spotify::protocol {

// Keys.
inline constexpr wchar_t kOp[] = L"op";
inline constexpr wchar_t kId[] = L"id";  // uint32: the request a reply belongs to
inline constexpr wchar_t kA[] = L"a";    // first string argument
inline constexpr wchar_t kB[] = L"b";    // second string argument
inline constexpr wchar_t kN[] = L"n";    // int64 argument
inline constexpr wchar_t kEv[] = L"ev";
inline constexpr wchar_t kJson[] = L"json";

// app -> task
inline constexpr wchar_t kHello[] = L"hello";                // a: the settings (JSON)
inline constexpr wchar_t kUpdateSettings[] = L"update_settings";  // a: settings
inline constexpr wchar_t kDeviceAuthBegin[] = L"device_auth_begin";
inline constexpr wchar_t kLoginCancel[] = L"login_cancel";
inline constexpr wchar_t kLogout[] = L"logout";
inline constexpr wchar_t kPlay[] = L"play";                  // a: request (JSON)
inline constexpr wchar_t kCommand[] = L"command";            // a: command, n: argument
inline constexpr wchar_t kAddToQueue[] = L"add_to_queue";    // a: uri
inline constexpr wchar_t kView[] = L"view";                  // id, a: kind, b: argument
inline constexpr wchar_t kLibraryWrite[] = L"library_write"; // id, a: set, b: uri, n: remove
inline constexpr wchar_t kPauseNow[] = L"pause_now";         // the play button, at once
inline constexpr wchar_t kResumeNow[] = L"resume_now";
inline constexpr wchar_t kFlushLog[] = L"flush_log";

// task -> app, besides the core's events
// {"init": rc, "credentials": bool, "error": "..."}: the answer to hello.
inline constexpr wchar_t kReady[] = L"ready";
// Sent by a task that has just started, so an app that spoke too early
// says hello again.
inline constexpr wchar_t kStarted[] = L"started";
// {"serial": n, "ms": position, "playing": bool}: what is being heard,
// twice a second while playing (the core's own position runs ahead of the
// sound by what is buffered).
inline constexpr wchar_t kHeard[] = L"heard";
// The phone has no voice for a DJ line's language.
inline constexpr wchar_t kNoVoice[] = L"no_voice";
// A play or add-to-queue the core refused: it is not connected.
inline constexpr wchar_t kNotConnected[] = L"not_connected";

}  // namespace spotify::protocol
