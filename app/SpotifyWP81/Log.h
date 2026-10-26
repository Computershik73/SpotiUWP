// Log.h -- the shell's diagnostic log, after gecko-w10m's client/Log.
//
// A phone has no debugger attached, so every line goes to a file in
// LocalState (flushed at once, since the process can die at any moment) and
// to OutputDebugString: spotify.log for the app, audio.log for its audio
// task, which runs in a process of its own. The Rust core, in the task,
// keeps its own spotifycore.log beside them.
#pragma once

#include <string>
#include <string_view>

namespace spotify {

class Log {
 public:
  static void Init(std::wstring_view localStatePath, std::wstring_view fileName = L"spotify.log");
  static void Write(std::wstring_view line);
  static void Write(std::wstring_view label, std::wstring_view value);
  static void WriteNum(std::wstring_view label, long long value);
  static void Flush();
  // For a fault handler: never waits for the lock (the faulting thread may
  // hold it) and does not flush; FlushFromFault once at the end of a report.
  static void WriteFromFault(std::wstring_view line);
  static void FlushFromFault();
  static std::wstring Path();
  // Copies the logs into Pictures\Spotify logs, which a phone shows over USB
  // (Windows Phone 8.1 has no Device Portal to browse LocalState). Blocking.
  // Returns how many were copied, or -1 with `error` set.
  static int Mirror(std::wstring* error = nullptr);
  // A marker in LocalState is there while the app runs and gone while it is
  // suspended; finding it at start means the last run crashed.
  static bool LastRunCrashed();
  static void MarkRunning(bool running);
};

std::wstring Widen(std::string_view utf8);
std::string Narrow(std::wstring_view wide);

}  // namespace spotify
