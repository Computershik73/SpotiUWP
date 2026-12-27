// Core.h -- the shell's side of spotifycore.dll (librespot, in Rust).
//
// The DLL is loaded by hand, not imported: if it cannot be loaded on some
// phone, the shell still starts, logs why, and says so on screen, instead of
// the loader ending the process before a single line is written.
//
// Events from the core arrive on the core's own threads. Everything here
// hands them to the UI thread first, so every handler below runs there.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>

#include "Json.h"

namespace spotify {

class Core {
 public:
  using Handler = std::function<void(std::wstring const& kind,
                                     json::JsonObject const& payload)>;
  using Reply = std::function<void(json::JsonObject const& payload)>;

  static Core& Get();

  // Loads spotifycore.dll and resolves its entry points. On failure `error`
  // says which step failed.
  bool Load(std::wstring& error);
  bool Loaded() const { return loaded_; }
  bool Init(std::wstring const& dataDir, std::wstring const& settingsJson);
  void UpdateSettings(std::wstring const& settingsJson);

  int Subscribe(Handler handler);
  void Unsubscribe(int token);

  // Sign-in.
  bool HasStoredCredentials();
  bool LoginStored();
  std::wstring OAuthBegin();
  bool IsOAuthRedirect(std::string const& url);
  void OAuthFinish(std::string const& url);
  void DeviceAuthBegin();
  void LoginCancel();
  void Logout();

  // Playback.
  bool Play(json::JsonObject const& request);
  bool Command(char const* cmd, int64_t arg = 0);
  bool AddToQueue(std::wstring const& uri);

  // Audio.
  uint32_t AudioRead(int16_t* dst, uint32_t samples, uint32_t timeoutMs);
  bool AudioActive();
  // Samples waiting in the core's queue.
  uint32_t AudioQueued();
  // Which track (its serial, as in the "track" event) and where in it the
  // next sample to be read is.
  uint32_t AudioPosition(uint32_t& serial);
  // The output was paused (or resumed) here, ahead of librespot.
  void AudioHold(bool hold);

  // Data. `reply` runs on the UI thread.
  void View(std::wstring const& kind, std::wstring const& arg, Reply reply);
  // Saves to or removes from the library; see sc_library_write.
  void LibraryWrite(std::wstring const& set, std::wstring const& uri, bool remove,
                    Reply reply);

  void FlushLog();

 private:
  static void __cdecl OnEvent(void* user, const char* kind, uint32_t id,
                              const char* json);
  void Deliver(std::wstring kind, uint32_t id, std::wstring payload);
  uint32_t NextId();

  bool loaded_ = false;
  HMODULE module_ = nullptr;
  winrt::Windows::UI::Core::CoreDispatcher dispatcher_{nullptr};

  std::mutex mutex_;
  std::map<int, Handler> handlers_;
  std::map<uint32_t, Reply> replies_;
  int nextToken_ = 1;
  uint32_t nextId_ = 1;

  // Entry points, in the order of include/spotifycore.h.
  using EventFn = void(__cdecl*)(void*, const char*, uint32_t, const char*);
  int32_t(__cdecl* init_)(const char*, const char*, EventFn, void*) = nullptr;
  void(__cdecl* update_settings_)(const char*) = nullptr;
  void(__cdecl* free_)(char*) = nullptr;
  void(__cdecl* flush_log_)() = nullptr;
  int32_t(__cdecl* has_stored_)() = nullptr;
  int32_t(__cdecl* login_stored_)() = nullptr;
  char*(__cdecl* oauth_begin_)() = nullptr;
  int32_t(__cdecl* oauth_is_redirect_)(const char*) = nullptr;
  void(__cdecl* oauth_finish_)(const char*) = nullptr;
  void(__cdecl* device_auth_begin_)() = nullptr;
  void(__cdecl* login_cancel_)() = nullptr;
  void(__cdecl* logout_)() = nullptr;
  int32_t(__cdecl* play_)(const char*) = nullptr;
  int32_t(__cdecl* command_)(const char*, int64_t) = nullptr;
  int32_t(__cdecl* add_to_queue_)(const char*) = nullptr;
  uint32_t(__cdecl* audio_read_)(int16_t*, uint32_t, uint32_t) = nullptr;
  int32_t(__cdecl* audio_active_)() = nullptr;
  uint32_t(__cdecl* audio_queued_)() = nullptr;
  uint32_t(__cdecl* audio_position_)(uint32_t*) = nullptr;
  void(__cdecl* audio_hold_)(int32_t) = nullptr;
  void(__cdecl* view_)(uint32_t, const char*, const char*) = nullptr;
  void(__cdecl* library_write_)(uint32_t, const char*, const char*, int32_t) = nullptr;
};

}  // namespace spotify
