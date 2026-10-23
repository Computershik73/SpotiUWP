#include "pch.h"
#include "AudioHost.h"

#include <winrt/Windows.System.h>

#include "../CrashProbe.h"
#include "../Json.h"
#include "../LiveTile.h"
#include "../Log.h"
#include "../Protocol.h"
#include "../Settings.h"
#include "AudioOutput.h"
#include "CoreDll.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Foundation::Collections;
using namespace winrt::Windows::Media::Playback;

namespace spotify {
namespace {

namespace proto = protocol;

std::wstring Text(ValueSet const& v, wchar_t const* key) {
  auto value = v.TryLookup(key);
  return value ? std::wstring(unbox_value_or<hstring>(value, hstring())) : std::wstring();
}

int64_t Int(ValueSet const& v, wchar_t const* key) {
  auto value = v.TryLookup(key);
  if (!value) return 0;
  if (auto i = value.try_as<IReference<int64_t>>()) return i.Value();
  if (auto i = value.try_as<IReference<int32_t>>()) return i.Value();
  if (auto i = value.try_as<IReference<uint32_t>>()) return i.Value();
  return 0;
}

// Played back to an app that says hello, in this order: who is signed in,
// what plays, how, and where it stands.
const wchar_t* const kReplayed[] = {L"session", L"track", L"modes", L"volume", L"controller", L"state", L"position"};

}  // namespace

AudioHost& AudioHost::Get() {
  // Never destroyed: the task's process ends without unloading this DLL
  // cleanly, and releasing players and threads from static destructors
  // during that would only crash on the way out.
  static AudioHost* instance = new AudioHost;
  return *instance;
}

void AudioHost::Start() {
  const std::wstring localState(winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path());
  Log::Init(localState, L"audio.log");
  probe::InstallProcessProbes();
  Log::Write(L"task: the audio task starts");
  try {
    using winrt::Windows::System::MemoryManager;
    Log::Write(L"task: memory limit " + std::to_wstring(MemoryManager::AppMemoryUsageLimit() / (1024 * 1024)) +
               L" MB");
  } catch (...) {
  }
  // The core's messages and the DJ's voice in the app's language.
  try {
    i18n::Init(Settings::Load().language);
  } catch (...) {
  }
  // Detached: it ends by itself when the task is cancelled (Stop).
  std::thread([this] { Worker(); }).detach();
  AudioOutput::Get().Start([this](std::function<void()> fn) { Post(std::move(fn)); });
  BackgroundMediaPlayer::MessageReceivedFromForeground(
      [this](auto const&, MediaPlayerDataReceivedEventArgs const& e) { OnMessage(e.Data()); });
  // An app that sent hello before this task listened is told to say it again.
  Send(proto::kStarted, 0, L"{}");
}

void AudioHost::Stop(std::wstring const& reason) {
  Log::Write(L"task: cancelled", reason);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  wake_.notify_all();
  CoreDll::Get().FlushLog();
  Log::Flush();
}

void AudioHost::Post(std::function<void()> fn) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.push_back(std::move(fn));
  }
  wake_.notify_one();
}

void AudioHost::Worker() {
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  for (;;) {
    std::function<void()> fn;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      // Twice a second, if nothing else comes: what the listener hears, for
      // the app's progress bar.
      wake_.wait_for(lock, std::chrono::milliseconds(500), [this] { return stopping_ || !queue_.empty(); });
      if (stopping_) return;
      if (!queue_.empty()) {
        fn = std::move(queue_.front());
        queue_.pop_front();
      }
    }
    if (fn) {
      try {
        fn();
      } catch (hresult_error const& e) {
        Log::Write(L"task: a step threw", std::wstring(e.message()));
      } catch (std::exception const& e) {
        Log::Write(L"task: a step threw", Widen(e.what()));
      }
    }
    SendHeard(false);
    LogMemory();
  }
}

// Once a minute: how much of its memory limit the task uses. A background
// audio task on Windows Phone 8.1 has a hard limit of its own, far below the
// app's, and is ended when it crosses it.
void AudioHost::LogMemory() {
  const uint64_t now = ::GetTickCount64();
  if (now - lastMemoryLog_ < 60'000) return;
  lastMemoryLog_ = now;
  try {
    using winrt::Windows::System::MemoryManager;
    Log::Write(L"task: memory " + std::to_wstring(MemoryManager::AppMemoryUsage() / (1024 * 1024)) + L" of " +
               std::to_wstring(MemoryManager::AppMemoryUsageLimit() / (1024 * 1024)) + L" MB");
  } catch (...) {
  }
}

void AudioHost::SendHeard(bool force) {
  const uint64_t now = ::GetTickCount64();
  const bool playing = AudioOutput::Get().WantPlaying();
  // While playing, every half second; once more when it stops.
  if (!force && !(playing && now - lastHeard_ >= 500) && !(heardPlaying_ && !playing)) return;
  uint32_t serial = 0;
  double ms = 0;
  if (!AudioOutput::Get().HeardPosition(serial, ms)) {
    if (!force && playing) return;
  }
  lastHeard_ = now;
  heardPlaying_ = playing;
  using namespace json;
  JsonObject o;
  o.Insert(L"serial", N(serial));
  o.Insert(L"ms", N(ms));
  o.Insert(L"playing", B(playing));
  Send(proto::kHeard, 0, std::wstring(o.Stringify()));
}

void AudioHost::Send(std::wstring const& kind, uint32_t id, std::wstring const& json) {
  try {
    ValueSet v;
    v.Insert(proto::kEv, box_value(hstring(kind)));
    v.Insert(proto::kId, box_value(id));
    v.Insert(proto::kJson, box_value(hstring(json)));
    BackgroundMediaPlayer::SendMessageToForeground(v);
  } catch (hresult_error const&) {
    // No app to hear it (closed, or suspended): the next hello catches up.
  }
}

void AudioHost::OnMessage(ValueSet const& message) {
  const std::wstring op = Text(message, proto::kOp);
  const uint32_t id = static_cast<uint32_t>(Int(message, proto::kId));
  const std::wstring a = Text(message, proto::kA);
  const std::wstring b = Text(message, proto::kB);
  const int64_t n = Int(message, proto::kN);
  Post([this, op, id, a, b, n] {
    auto& core = CoreDll::Get();
    if (op == proto::kHello) {
      Hello(a);
      return;
    }
    if (!coreStarted_) {
      Log::Write(L"task: " + op + L" before the core started");
      return;
    }
    if (op == proto::kUpdateSettings) {
      core.UpdateSettings(Narrow(a));
    } else if (op == proto::kDeviceAuthBegin) {
      core.DeviceAuthBegin();
    } else if (op == proto::kLoginCancel) {
      core.LoginCancel();
    } else if (op == proto::kLogout) {
      core.Logout();
    } else if (op == proto::kPlay) {
      if (!core.Play(Narrow(a))) Send(proto::kNotConnected, 0, L"{}");
    } else if (op == proto::kCommand) {
      core.Command(Narrow(a).c_str(), n);
    } else if (op == proto::kAddToQueue) {
      if (!core.AddToQueue(Narrow(a))) Send(proto::kNotConnected, 0, L"{}");
    } else if (op == proto::kView) {
      core.View(id, Narrow(a), Narrow(b));
    } else if (op == proto::kLibraryWrite) {
      core.LibraryWrite(id, Narrow(a), Narrow(b), n != 0);
    } else if (op == proto::kPauseNow) {
      AudioOutput::Get().PauseNow();
      core.Command("pause");
      SendHeard(true);
    } else if (op == proto::kResumeNow) {
      AudioOutput::Get().ResumeNow();
      core.Command("play");
    } else if (op == proto::kFlushLog) {
      core.FlushLog();
      Log::Flush();
    } else {
      Log::Write(L"task: unknown op " + op);
    }
  });
}

// The app is there (again): start the core if this is the first time, tell
// the app how things stand, and replay what is playing.
void AudioHost::Hello(std::wstring const& settings) {
  auto& core = CoreDll::Get();
  if (!coreStarted_) {
    std::wstring error;
    if (!core.Load(error)) {
      initResult_ = -1;
      initError_ = T(L"Не удалось загрузить ядро librespot.\n") + error;
    } else {
      const std::wstring localState(winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path());
      initResult_ = core.Init(localState, Narrow(settings), [this](std::string kind, uint32_t id, std::string json) {
        Post([this, kind = std::move(kind), id, json = std::move(json)] { OnCoreEvent(kind, id, json); });
      });
      if (initResult_ < 0) {
        initError_ = T(L"Ядро librespot не запустилось. Подробности в spotifycore.log.");
      } else {
        coreStarted_ = true;
      }
    }
  }
  const bool credentials = coreStarted_ && core.HasStoredCredentials();
  if (credentials && !loginStarted_) {
    loginStarted_ = true;
    Log::Write(L"task: stored credentials found, connecting");
    core.LoginStored();
  }
  using namespace json;
  JsonObject ready;
  ready.Insert(L"init", N(initResult_));
  ready.Insert(L"credentials", B(credentials));
  ready.Insert(L"error", S(initError_));
  Send(proto::kReady, 0, std::wstring(ready.Stringify()));
  for (auto const* kind : kReplayed) {
    auto it = last_.find(kind);
    if (it != last_.end()) Send(kind, 0, it->second);
  }
  SendHeard(true);
}

// The playback half of what the Windows 10 Mobile shell did with the core's
// events (Shell::OnCoreEvent there); the screens get every event as it is.
void AudioHost::OnCoreEvent(std::string const& kindUtf8, uint32_t id, std::string const& jsonUtf8) {
  using namespace json;
  const std::wstring kind = Widen(kindUtf8);
  const std::wstring payload = Widen(jsonUtf8);
  Send(kind, id, payload);
  if (id != 0) return;  // a reply to one of the app's requests
  auto p = Parse(payload);
  if (!p) return;
  auto& audio = AudioOutput::Get();
  for (auto const* replayed : kReplayed) {
    if (kind == replayed) last_[kind] = payload;
  }
  if (kind == L"session") {
    const auto state = Str(p, L"state");
    // A session is running (or retrying by itself) after a device-code
    // sign-in too: the next hello must not start another one, which would
    // tear this one down (the core's start_session) and stop the music.
    if (state == L"connecting" || state == L"reconnecting" || state == L"connected" ||
        state == L"offline" || state == L"not_premium") {
      loginStarted_ = true;
    }
    if (state == L"logged_out") {
      loginStarted_ = false;
      playingUri_.clear();
      audio.OnStopped();
      tile::Clear();
      // Nothing of the last account is replayed to the next.
      last_.clear();
      last_[kind] = payload;
    } else if (state == L"auth_failed") {
      loginStarted_ = false;
    }
  } else if (kind == L"track") {
    // The user moved to another track: what the player buffered of the old
    // one must not be heard first. A track played into from the end of the
    // last one (gapless) keeps it.
    const auto uri = Str(p, L"uri");
    if (!Bool(p, L"continues") && !playingUri_.empty() && uri != playingUri_ && !resetSincePause_) {
      resetSincePause_ = true;
      audio.Reset();
    }
    playingUri_ = uri;
    const auto cover = Str(p, L"cover");
    const auto coverSmall = Str(p, L"cover_small", cover);
    audio.SetTrack(Str(p, L"title"), Str(p, L"artist"), Str(p, L"album"), coverSmall);
    // The Start tile shows it too, whether the app is open or not.
    tile::ShowTrack(Str(p, L"title"), Str(p, L"artist"), Str(p, L"album"), coverSmall);
  } else if (kind == L"state") {
    const auto state = Str(p, L"state");
    Log::Write(L"task: librespot " + state);
    if (state == L"loading" && !Bool(p, L"continues") && !resetSincePause_) {
      resetSincePause_ = true;
      audio.Reset();
    }
    if (state == L"playing") {
      resetSincePause_ = false;
      audio.OnPlaying();
    } else if (state == L"paused") {
      resetSincePause_ = false;
      audio.OnPaused();
      SendHeard(true);
    } else if (state == L"stopped") {
      resetSincePause_ = false;
      audio.OnStopped();
      SendHeard(true);
    }
  } else if (kind == L"position") {
    // After a seek, the player's read-ahead is of the old position.
    if (Bool(p, L"seeked")) audio.Reset();
  } else if (kind == L"volume") {
    audio.SetVolume(Num(p, L"volume", 65535) / 65535.0);
  } else if (kind == L"narration") {
    // The DJ's line: the app shows it; spoken here if the user wants the voice.
    if (Settings::Load().djVoice && !audio.Speak(Str(p, L"text"), Str(p, L"lang", L"en-US")) && !toldNoVoice_) {
      toldNoVoice_ = true;
      Send(proto::kNoVoice, 0, L"{}");
    }
  }
}

}  // namespace spotify
