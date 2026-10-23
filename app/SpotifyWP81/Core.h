// Core.h -- the screens' side of librespot.
//
// librespot runs in the app's background audio task, in a process of its own
// (see Protocol.h and audio/AudioHost.h); this class reaches it through
// BackgroundMediaPlayer's messages. Its calls are the Windows 10 Mobile
// shell's calls into spotifycore.dll, made asynchronous: each is sent and
// returns at once, and what the core answers arrives as events.
//
// Events reach the UI thread first, so every handler below runs there.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "Json.h"

namespace spotify {

class Core {
 public:
  using Handler = std::function<void(std::wstring const& kind, json::JsonObject const& payload)>;
  using Reply = std::function<void(json::JsonObject const& payload)>;

  static Core& Get();

  // Starts the audio task (or reaches the running one) and hands it the
  // settings. The task answers with a "ready" event: {"init": rc,
  // "credentials": bool, "error": text}, then plays back what is playing.
  void Connect(std::wstring const& settingsJson);
  // Again after the app comes back from suspension: the task may have been
  // ended meanwhile, and the app has missed whatever happened.
  void Reconnect();
  // The task answered and its core runs.
  bool Loaded() const { return loaded_; }
  void UpdateSettings(std::wstring const& settingsJson);

  int Subscribe(Handler handler);
  void Unsubscribe(int token);

  // Sign-in.
  void DeviceAuthBegin();
  void LoginCancel();
  void Logout();

  // Playback. A refused play comes back as a "not_connected" event.
  void Play(json::JsonObject const& request);
  void Command(char const* cmd, int64_t arg = 0);
  void AddToQueue(std::wstring const& uri);
  // The play button: the task stops or starts the sound at once, then tells
  // librespot.
  void PauseNow();
  void ResumeNow();
  // What the listener hears: the track's serial and the position in it, as
  // the task last reported, carried on by the clock while playing.
  bool HeardPosition(uint32_t& serial, double& ms) const;

  // Data. `reply` runs on the UI thread.
  void View(std::wstring const& kind, std::wstring const& arg, Reply reply);
  // Saves to or removes from the library; see sc_library_write.
  void LibraryWrite(std::wstring const& set, std::wstring const& uri, bool remove, Reply reply);

  void FlushLog();

 private:
  struct Message {
    std::wstring op;
    uint32_t id = 0;
    std::wstring a, b;
    int64_t n = 0;
  };
  void Listen();
  void Send(Message const& m);
  bool SendNow(Message const& m);
  void OnMessage(winrt::Windows::Foundation::Collections::ValueSet const& v);
  void Deliver(std::wstring kind, uint32_t id, std::wstring payload);
  uint32_t NextId();
  void Hello();

  bool loaded_ = false;
  bool ready_ = false;
  bool listening_ = false;
  std::wstring settings_;
  winrt::event_token listenToken_{};
  winrt::Windows::UI::Core::CoreDispatcher dispatcher_{nullptr};
  winrt::Windows::UI::Xaml::DispatcherTimer retry_{nullptr};
  winrt::Windows::UI::Xaml::DispatcherTimer watchdog_{nullptr};
  int helloAttempts_ = 0;
  // What the app asked for before the task was ready, sent once it is.
  std::vector<Message> pending_;

  std::mutex mutex_;
  std::map<int, Handler> handlers_;
  std::map<uint32_t, Reply> replies_;
  int nextToken_ = 1;
  uint32_t nextId_ = 1;

  // The task's last "heard" report.
  uint32_t heardSerial_ = 0;
  double heardMs_ = 0;
  bool heardPlaying_ = false;
  unsigned long long heardAt_ = 0;
};

}  // namespace spotify
