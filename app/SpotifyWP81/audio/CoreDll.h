// CoreDll.h -- spotifycore.dll (librespot, in Rust), as the audio task
// loads it.
//
// The DLL is loaded by hand, not imported: if it cannot be loaded on some
// phone, the task still runs, logs why and tells the app, instead of the
// loader ending the process before a single line is written.
//
// Events arrive on the core's own threads, through the function given to
// Init; whoever receives them must not call back into the core from there.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace spotify {

class CoreDll {
 public:
  using EventFn = std::function<void(std::string kind, uint32_t id, std::string json)>;

  static CoreDll& Get();

  // Loads the DLL and resolves its entry points; `error` says which step
  // failed.
  bool Load(std::wstring& error);
  bool Loaded() const { return loaded_; }
  // sc_init: 0 started, 1 already running, negative failed.
  int Init(std::wstring const& dataDir, std::string const& settingsJson, EventFn onEvent);
  void UpdateSettings(std::string const& settingsJson);

  bool HasStoredCredentials();
  bool LoginStored();
  void DeviceAuthBegin();
  void LoginCancel();
  void Logout();

  bool Play(std::string const& requestJson);
  bool Command(char const* cmd, int64_t arg = 0);
  bool AddToQueue(std::string const& uri);

  uint32_t AudioRead(int16_t* dst, uint32_t samples, uint32_t timeoutMs);
  bool AudioActive();
  uint32_t AudioQueued();
  uint32_t AudioPosition(uint32_t& serial);
  void AudioHold(bool hold);

  void View(uint32_t id, std::string const& kind, std::string const& arg);
  void LibraryWrite(uint32_t id, std::string const& set, std::string const& uri, bool remove);
  void FlushLog();

 private:
  static void __cdecl OnEvent(void* user, const char* kind, uint32_t id, const char* json);

  bool loaded_ = false;
  HMODULE module_ = nullptr;
  EventFn onEvent_;

  // Entry points, in the order of core/include/spotifycore.h.
  using RawEventFn = void(__cdecl*)(void*, const char*, uint32_t, const char*);
  int32_t(__cdecl* init_)(const char*, const char*, RawEventFn, void*) = nullptr;
  void(__cdecl* update_settings_)(const char*) = nullptr;
  void(__cdecl* flush_log_)() = nullptr;
  int32_t(__cdecl* has_stored_)() = nullptr;
  int32_t(__cdecl* login_stored_)() = nullptr;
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
