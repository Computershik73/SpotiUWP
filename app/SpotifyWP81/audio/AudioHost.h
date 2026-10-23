// AudioHost.h -- the audio task's side of the app: librespot, the player,
// and the messages to and from the screens (see Protocol.h).
//
// Everything here runs on one worker thread of its own: the app's messages
// and the core's events are queued to it in the order they come, so the
// player follows the core exactly as the Windows 10 Mobile shell's UI thread
// made it, and nothing calls back into the core from the core's own threads.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace spotify {

class AudioHost {
 public:
  static AudioHost& Get();

  // From the task's Run: starts the worker, the player and the message
  // channel, and tells an app that may be waiting that the task is up.
  void Start();
  // The task is being cancelled; the process ends soon after.
  void Stop(std::wstring const& reason);

 private:
  void Post(std::function<void()> fn);
  void Worker();
  void OnMessage(winrt::Windows::Foundation::Collections::ValueSet const& message);
  void Hello(std::wstring const& settings);
  void OnCoreEvent(std::string const& kind, uint32_t id, std::string const& json);
  void Send(std::wstring const& kind, uint32_t id, std::wstring const& json);
  void SendHeard(bool force);
  void LogMemory();

  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<std::function<void()>> queue_;
  std::thread worker_;
  bool stopping_ = false;

  // Worker-only state.
  bool coreStarted_ = false;
  int initResult_ = 0;
  std::wstring initError_;
  bool loginStarted_ = false;
  std::wstring playingUri_;
  bool resetSincePause_ = false;
  bool toldNoVoice_ = false;
  bool heardPlaying_ = false;
  uint64_t lastHeard_ = 0;
  uint64_t lastMemoryLog_ = 0;
  // The last payload of each playback event, for an app that comes back.
  std::map<std::wstring, std::wstring> last_;
};

}  // namespace spotify
