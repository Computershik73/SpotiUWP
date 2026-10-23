// Settings.h -- the user's choices, kept in the app's LocalSettings and
// handed to the core as JSON (see core/src/state.rs, struct Settings).
#pragma once

#include <string>

namespace spotify {

struct Settings {
  std::wstring deviceName = L"Windows Phone";
  int bitrate = 160;
  bool normalisation = true;
  bool gapless = true;
  int cacheMb = 256;
  bool verboseLog = false;
  // "" = the system's proxy, "direct", or host:port of an HTTP proxy.
  std::wstring proxy;
  // Whether the AI DJ's lines are spoken, not only shown.
  bool djVoice = true;
  // Keep played tracks for listening without a connection.
  bool offline = false;
  // The app's language: "" for the phone's, or a code from i18n::Languages().
  std::wstring language;

  static Settings Load();
  void Save() const;
  std::wstring ToJson() const;
};

}  // namespace spotify
