#include "pch.h"
#include "CoreDll.h"

#include "../Log.h"

namespace spotify {

CoreDll& CoreDll::Get() {
  // Never destroyed: the task's process ends without unloading this DLL
  // cleanly, and releasing players and threads from static destructors
  // during that would only crash on the way out.
  static CoreDll* instance = new CoreDll;
  return *instance;
}

bool CoreDll::Load(std::wstring& error) {
  if (loaded_) return true;
  // By its full path in the package. LoadPackagedLibrary, the documented
  // way, lives in PhoneAppModelHost.dll on Windows Phone 8.1 and in an
  // api-set on Windows 10; LoadLibraryExW is in both, and the loader's error
  // is the same: 126 names a missing dependency (an api-set or DLL the phone
  // does not have), 127 a missing function, 193 a wrong architecture.
  std::wstring path(winrt::Windows::ApplicationModel::Package::Current().InstalledLocation().Path());
  path += L"\\spotifycore.dll";
  module_ = ::LoadLibraryExW(path.c_str(), nullptr, 0);
  if (!module_) {
    error = T(L"spotifycore.dll не загрузилась, ошибка ") + std::to_wstring(::GetLastError());
    Log::Write(error);
    return false;
  }
  bool ok = true;
  auto get = [&](auto& fn, const char* name) {
    fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(::GetProcAddress(module_, name));
    if (!fn) {
      Log::Write(L"core: missing export " + Widen(name));
      ok = false;
    }
  };
  get(init_, "sc_init");
  get(update_settings_, "sc_update_settings");
  get(flush_log_, "sc_flush_log");
  get(has_stored_, "sc_has_stored_credentials");
  get(login_stored_, "sc_login_stored");
  get(device_auth_begin_, "sc_device_auth_begin");
  get(login_cancel_, "sc_login_cancel");
  get(logout_, "sc_logout");
  get(play_, "sc_play");
  get(command_, "sc_command");
  get(add_to_queue_, "sc_add_to_queue");
  get(audio_read_, "sc_audio_read");
  get(audio_active_, "sc_audio_active");
  get(audio_queued_, "sc_audio_queued");
  get(audio_position_, "sc_audio_position");
  get(audio_hold_, "sc_audio_hold");
  get(view_, "sc_view");
  get(library_write_, "sc_library_write");
  if (!ok) {
    error = T(L"spotifycore.dll другой версии: не хватает функций");
    return false;
  }
  loaded_ = true;
  Log::Write(L"core: spotifycore.dll loaded");
  return true;
}

int CoreDll::Init(std::wstring const& dataDir, std::string const& settingsJson, EventFn onEvent) {
  if (!loaded_) return -100;
  onEvent_ = std::move(onEvent);
  const int32_t rc = init_(Narrow(dataDir).c_str(), settingsJson.c_str(), &CoreDll::OnEvent, this);
  Log::WriteNum(L"core: sc_init", rc);
  return rc;
}

void __cdecl CoreDll::OnEvent(void* user, const char* kind, uint32_t id, const char* json) {
  auto* self = static_cast<CoreDll*>(user);
  // Copied here: the strings are only valid for the duration of the call.
  if (self->onEvent_) self->onEvent_(kind ? kind : "", id, json ? json : "{}");
}

void CoreDll::UpdateSettings(std::string const& settingsJson) {
  if (loaded_) update_settings_(settingsJson.c_str());
}

bool CoreDll::HasStoredCredentials() { return loaded_ && has_stored_() != 0; }
bool CoreDll::LoginStored() { return loaded_ && login_stored_() != 0; }

void CoreDll::DeviceAuthBegin() {
  if (loaded_) device_auth_begin_();
}

void CoreDll::LoginCancel() {
  if (loaded_) login_cancel_();
}

void CoreDll::Logout() {
  if (loaded_) logout_();
}

bool CoreDll::Play(std::string const& requestJson) {
  if (!loaded_) return false;
  const int32_t rc = play_(requestJson.c_str());
  if (rc != 0) Log::WriteNum(L"core: play failed", rc);
  return rc == 0;
}

bool CoreDll::Command(char const* cmd, int64_t arg) { return loaded_ && command_(cmd, arg) == 0; }

bool CoreDll::AddToQueue(std::string const& uri) { return loaded_ && add_to_queue_(uri.c_str()) == 0; }

uint32_t CoreDll::AudioRead(int16_t* dst, uint32_t samples, uint32_t timeoutMs) {
  return loaded_ ? audio_read_(dst, samples, timeoutMs) : 0;
}

bool CoreDll::AudioActive() { return loaded_ && audio_active_() != 0; }

uint32_t CoreDll::AudioQueued() { return loaded_ ? audio_queued_() : 0; }

uint32_t CoreDll::AudioPosition(uint32_t& serial) {
  serial = 0;
  return loaded_ ? audio_position_(&serial) : 0;
}

void CoreDll::AudioHold(bool hold) {
  if (loaded_) audio_hold_(hold ? 1 : 0);
}

void CoreDll::View(uint32_t id, std::string const& kind, std::string const& arg) {
  if (loaded_) view_(id, kind.c_str(), arg.c_str());
}

void CoreDll::LibraryWrite(uint32_t id, std::string const& set, std::string const& uri, bool remove) {
  if (loaded_) library_write_(id, set.c_str(), uri.c_str(), remove ? 1 : 0);
}

void CoreDll::FlushLog() {
  if (loaded_) flush_log_();
}

}  // namespace spotify
