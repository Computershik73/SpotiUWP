#include "pch.h"
#include "Core.h"

#include "Log.h"

using namespace winrt;
using namespace winrt::Windows::UI::Core;

namespace spotify {

Core& Core::Get() {
  static Core instance;
  return instance;
}

bool Core::Load(std::wstring& error) {
  if (loaded_) return true;
  // LoadPackagedLibrary is the app-container way to load a DLL from the
  // package, and the error it gives is the loader's own: 126 names a missing
  // dependency (an api-set or DLL the phone does not have), 193 a wrong
  // architecture.
  module_ = ::LoadPackagedLibrary(L"spotifycore.dll", 0);
  if (!module_) {
    error = T(L"spotifycore.dll не загрузилась, ошибка ") +
            std::to_wstring(::GetLastError());
    Log::Write(error);
    return false;
  }
  bool ok = true;
  auto get = [&](auto& fn, const char* name) {
    fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(
        ::GetProcAddress(module_, name));
    if (!fn) {
      Log::Write(L"core: missing export " + Widen(name));
      ok = false;
    }
  };
  get(init_, "sc_init");
  get(update_settings_, "sc_update_settings");
  get(free_, "sc_free");
  get(flush_log_, "sc_flush_log");
  get(has_stored_, "sc_has_stored_credentials");
  get(login_stored_, "sc_login_stored");
  get(oauth_begin_, "sc_oauth_begin");
  get(oauth_is_redirect_, "sc_oauth_is_redirect");
  get(oauth_finish_, "sc_oauth_finish");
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

bool Core::Init(std::wstring const& dataDir, std::wstring const& settingsJson) {
  if (!loaded_) return false;
  dispatcher_ = winrt::Windows::UI::Xaml::Window::Current().Dispatcher();
  int32_t rc = init_(Narrow(dataDir).c_str(), Narrow(settingsJson).c_str(),
                     &Core::OnEvent, this);
  Log::WriteNum(L"core: sc_init", rc);
  return rc >= 0;
}

void Core::UpdateSettings(std::wstring const& settingsJson) {
  if (loaded_) update_settings_(Narrow(settingsJson).c_str());
}

int Core::Subscribe(Handler handler) {
  std::lock_guard<std::mutex> lock(mutex_);
  int token = nextToken_++;
  handlers_[token] = std::move(handler);
  return token;
}

void Core::Unsubscribe(int token) {
  std::lock_guard<std::mutex> lock(mutex_);
  handlers_.erase(token);
}

void __cdecl Core::OnEvent(void* user, const char* kind, uint32_t id,
                           const char* json) {
  auto* self = static_cast<Core*>(user);
  // Copied here: the strings are only valid for the duration of the call.
  self->Deliver(Widen(kind ? kind : ""), id, Widen(json ? json : "{}"));
}

void Core::Deliver(std::wstring kind, uint32_t id, std::wstring payload) {
  if (!dispatcher_) return;
  dispatcher_.RunAsync(
      CoreDispatcherPriority::Normal,
      [this, kind = std::move(kind), id, payload = std::move(payload)]() {
        auto obj = json::Parse(payload);
        if (!obj) {
          Log::Write(L"core: unparsable " + kind + L" event");
          return;
        }
        if (id != 0) {
          Reply reply;
          {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = replies_.find(id);
            if (it != replies_.end()) {
              reply = std::move(it->second);
              replies_.erase(it);
            }
          }
          if (reply) {
            try {
              reply(obj);
            } catch (winrt::hresult_error const& e) {
              Log::Write(L"ui: reply handler threw", std::wstring(e.message()));
            }
          }
          return;
        }
        std::map<int, Handler> handlers;
        {
          std::lock_guard<std::mutex> lock(mutex_);
          handlers = handlers_;
        }
        for (auto& [token, handler] : handlers) {
          try {
            handler(kind, obj);
          } catch (winrt::hresult_error const& e) {
            Log::Write(L"ui: " + kind + L" handler threw",
                       std::wstring(e.message()));
          }
        }
      });
}

uint32_t Core::NextId() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (nextId_ == 0) nextId_ = 1;
  return nextId_++;
}

bool Core::HasStoredCredentials() { return loaded_ && has_stored_() != 0; }
bool Core::LoginStored() { return loaded_ && login_stored_() != 0; }

std::wstring Core::OAuthBegin() {
  if (!loaded_) return {};
  char* url = oauth_begin_();
  if (!url) return {};
  std::wstring out = Widen(url);
  free_(url);
  return out;
}

bool Core::IsOAuthRedirect(std::string const& url) {
  return loaded_ && oauth_is_redirect_(url.c_str()) != 0;
}

void Core::OAuthFinish(std::string const& url) {
  if (loaded_) oauth_finish_(url.c_str());
}

void Core::DeviceAuthBegin() {
  if (loaded_) device_auth_begin_();
}

void Core::LoginCancel() {
  if (loaded_) login_cancel_();
}

void Core::Logout() {
  if (loaded_) logout_();
}

bool Core::Play(json::JsonObject const& request) {
  if (!loaded_) return false;
  std::string text = Narrow(std::wstring(request.Stringify()));
  int32_t rc = play_(text.c_str());
  if (rc != 0) Log::WriteNum(L"core: play failed", rc);
  return rc == 0;
}

bool Core::Command(char const* cmd, int64_t arg) {
  return loaded_ && command_(cmd, arg) == 0;
}

bool Core::AddToQueue(std::wstring const& uri) {
  return loaded_ && add_to_queue_(Narrow(uri).c_str()) == 0;
}

uint32_t Core::AudioRead(int16_t* dst, uint32_t samples, uint32_t timeoutMs) {
  return loaded_ ? audio_read_(dst, samples, timeoutMs) : 0;
}

bool Core::AudioActive() { return loaded_ && audio_active_() != 0; }

uint32_t Core::AudioQueued() { return loaded_ ? audio_queued_() : 0; }

uint32_t Core::AudioPosition(uint32_t& serial) {
  serial = 0;
  return loaded_ ? audio_position_(&serial) : 0;
}

void Core::AudioHold(bool hold) {
  if (loaded_) audio_hold_(hold ? 1 : 0);
}

void Core::View(std::wstring const& kind, std::wstring const& arg, Reply reply) {
  if (!loaded_) return;
  uint32_t id = NextId();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    replies_[id] = std::move(reply);
  }
  view_(id, Narrow(kind).c_str(), Narrow(arg).c_str());
}

void Core::LibraryWrite(std::wstring const& set, std::wstring const& uri,
                        bool remove, Reply reply) {
  if (!loaded_) return;
  uint32_t id = NextId();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    replies_[id] = std::move(reply);
  }
  library_write_(id, Narrow(set).c_str(), Narrow(uri).c_str(), remove ? 1 : 0);
}

void Core::FlushLog() {
  if (loaded_) flush_log_();
}

}  // namespace spotify
