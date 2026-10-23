#include "pch.h"
#include "Core.h"

#include "Log.h"
#include "Protocol.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Foundation::Collections;
using namespace winrt::Windows::Media::Playback;
using namespace winrt::Windows::UI::Core;

namespace spotify {
namespace {

namespace proto = protocol;

std::wstring Text(ValueSet const& v, wchar_t const* key) {
  auto value = v.TryLookup(key);
  return value ? std::wstring(unbox_value_or<hstring>(value, hstring())) : std::wstring();
}

// The task's process is gone (it crashed, or the system ended it): the
// errors a call on its player gives then.
bool TaskGone(hresult const code) {
  return code == hresult(0x800706BA)     // RPC_S_SERVER_UNAVAILABLE
         || code == hresult(0x800706BE)  // RPC_S_CALL_FAILED
         || code == hresult(0x80010108)  // RPC_E_DISCONNECTED
         || code == hresult(0x80010012);  // RPC_E_SERVER_DIED_DNE
}

}  // namespace

Core& Core::Get() {
  static Core instance;
  return instance;
}

void Core::Listen() {
  if (listening_) return;
  // Subscribing reaches BackgroundMediaPlayer, which starts the task if it
  // is not running.
  listenToken_ = BackgroundMediaPlayer::MessageReceivedFromBackground(
      [this](auto const&, MediaPlayerDataReceivedEventArgs const& e) { OnMessage(e.Data()); });
  listening_ = true;
}

void Core::Connect(std::wstring const& settingsJson) {
  dispatcher_ = winrt::Windows::UI::Xaml::Window::Current().Dispatcher();
  settings_ = settingsJson;
  // A task that does not answer is asked again; one that keeps silent is
  // shut down and started afresh.
  retry_ = winrt::Windows::UI::Xaml::DispatcherTimer();
  retry_.Interval(std::chrono::seconds(3));
  retry_.Tick([this](auto const&, auto const&) {
    if (ready_) {
      retry_.Stop();
      return;
    }
    ++helloAttempts_;
    Log::WriteNum(L"core: the audio task has not answered, attempt", helloAttempts_);
    if (helloAttempts_ % 3 == 0) {
      try {
        BackgroundMediaPlayer::MessageReceivedFromBackground(listenToken_);
        BackgroundMediaPlayer::Shutdown();
      } catch (hresult_error const&) {
      }
      listening_ = false;
    }
    Hello();
  });
  // While the task plays it reports what is heard twice a second. Silence
  // for longer means the task is gone (the system ends one that crosses its
  // memory limit, without a word to the app): hello starts a new one.
  watchdog_ = winrt::Windows::UI::Xaml::DispatcherTimer();
  watchdog_.Interval(std::chrono::seconds(5));
  watchdog_.Tick([this](auto const&, auto const&) {
    if (ready_ && heardPlaying_ && ::GetTickCount64() - heardAt_ > 8000) {
      Log::Write(L"core: the audio task stopped reporting while playing, saying hello again");
      heardPlaying_ = false;
      Hello();
    }
  });
  watchdog_.Start();
  Hello();
}

void Core::Reconnect() {
  if (!dispatcher_) return;
  Log::Write(L"core: back from suspension, saying hello to the audio task");
  Hello();
}

void Core::Hello() {
  ready_ = false;
  try {
    Listen();
  } catch (hresult_error const& e) {
    Log::Write(L"core: BackgroundMediaPlayer unavailable", std::wstring(e.message()));
  }
  Message m;
  m.op = proto::kHello;
  m.a = settings_;
  SendNow(m);
  retry_.Start();
}

bool Core::SendNow(Message const& m) {
  try {
    ValueSet v;
    v.Insert(proto::kOp, box_value(hstring(m.op)));
    if (m.id) v.Insert(proto::kId, box_value(m.id));
    if (!m.a.empty()) v.Insert(proto::kA, box_value(hstring(m.a)));
    if (!m.b.empty()) v.Insert(proto::kB, box_value(hstring(m.b)));
    if (m.n) v.Insert(proto::kN, box_value(m.n));
    BackgroundMediaPlayer::SendMessageToBackground(v);
    return true;
  } catch (hresult_error const& e) {
    Log::Write(L"core: the audio task did not take " + m.op, std::wstring(e.message()));
    if (TaskGone(e.code())) {
      // Forgotten, so the next hello starts a new task and listens to it.
      try {
        BackgroundMediaPlayer::MessageReceivedFromBackground(listenToken_);
        BackgroundMediaPlayer::Shutdown();
      } catch (hresult_error const&) {
      }
      listening_ = false;
      ready_ = false;
    }
    return false;
  }
}

void Core::Send(Message const& m) {
  if (!ready_) {
    pending_.push_back(m);
    return;
  }
  if (!SendNow(m)) {
    pending_.push_back(m);
    Hello();
  }
}

void Core::UpdateSettings(std::wstring const& settingsJson) {
  settings_ = settingsJson;
  Send({proto::kUpdateSettings, 0, settingsJson});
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

void Core::OnMessage(ValueSet const& v) {
  uint32_t id = 0;
  if (auto value = v.TryLookup(proto::kId)) id = unbox_value_or<uint32_t>(value, 0);
  Deliver(Text(v, proto::kEv), id, Text(v, proto::kJson));
}

void Core::Deliver(std::wstring kind, uint32_t id, std::wstring payload) {
  if (!dispatcher_) return;
  dispatcher_.RunAsync(CoreDispatcherPriority::Normal, [this, kind = std::move(kind), id,
                                                         payload = std::move(payload)]() {
    if (kind == proto::kStarted) {
      // A task that started after the hello was sent did not hear it.
      if (!ready_) Hello();
      return;
    }
    auto obj = json::Parse(payload.empty() ? L"{}" : payload);
    if (!obj) {
      Log::Write(L"core: unparsable " + kind + L" event");
      return;
    }
    if (kind == proto::kHeard) {
      heardSerial_ = static_cast<uint32_t>(json::Num(obj, L"serial"));
      heardMs_ = json::Num(obj, L"ms");
      heardPlaying_ = json::Bool(obj, L"playing");
      heardAt_ = ::GetTickCount64();
      return;
    }
    if (kind == proto::kReady) {
      const bool first = !loaded_;
      ready_ = true;
      helloAttempts_ = 0;
      retry_.Stop();
      loaded_ = json::Num(obj, L"init", -1) >= 0;
      Log::Write(std::wstring(L"core: the audio task is ready") + (loaded_ ? L"" : L", its core is not") +
                 (first ? L"" : L" (again)"));
      if (loaded_) {
        auto pending = std::move(pending_);
        pending_.clear();
        for (auto const& m : pending) Send(m);
      }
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
        } catch (hresult_error const& e) {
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
      } catch (hresult_error const& e) {
        Log::Write(L"ui: " + kind + L" handler threw", std::wstring(e.message()));
      }
    }
  });
}

uint32_t Core::NextId() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (nextId_ == 0) nextId_ = 1;
  return nextId_++;
}

void Core::DeviceAuthBegin() { Send({proto::kDeviceAuthBegin}); }
void Core::LoginCancel() { Send({proto::kLoginCancel}); }
void Core::Logout() { Send({proto::kLogout}); }

void Core::Play(json::JsonObject const& request) {
  Send({proto::kPlay, 0, std::wstring(request.Stringify())});
}

void Core::Command(char const* cmd, int64_t arg) {
  Message m;
  m.op = proto::kCommand;
  m.a = Widen(cmd);
  m.n = arg;
  Send(m);
}

void Core::AddToQueue(std::wstring const& uri) { Send({proto::kAddToQueue, 0, uri}); }

void Core::PauseNow() {
  heardPlaying_ = false;
  Send({proto::kPauseNow});
}

void Core::ResumeNow() { Send({proto::kResumeNow}); }

bool Core::HeardPosition(uint32_t& serial, double& ms) const {
  if (heardSerial_ == 0) return false;
  serial = heardSerial_;
  ms = heardMs_ + (heardPlaying_ ? double(::GetTickCount64() - heardAt_) : 0.0);
  return true;
}

void Core::View(std::wstring const& kind, std::wstring const& arg, Reply reply) {
  const uint32_t id = NextId();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    replies_[id] = std::move(reply);
  }
  Send({proto::kView, id, kind, arg});
}

void Core::LibraryWrite(std::wstring const& set, std::wstring const& uri, bool remove, Reply reply) {
  const uint32_t id = NextId();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    replies_[id] = std::move(reply);
  }
  Message m;
  m.op = proto::kLibraryWrite;
  m.id = id;
  m.a = set;
  m.b = uri;
  m.n = remove ? 1 : 0;
  Send(m);
}

void Core::FlushLog() {
  if (ready_) SendNow({proto::kFlushLog});
}

}  // namespace spotify
