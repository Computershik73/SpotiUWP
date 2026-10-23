// AudioOutput.h -- where librespot's PCM becomes sound, in the audio task.
//
// BackgroundMediaPlayer's MediaPlayer playing a MediaStreamSource that never
// ends, fed from the core's audio queue. On Windows Phone 8.1 that player is
// the one the phone keeps playing with the screen off and the app closed, and
// the one the lock screen and the volume flyout's media controls attach to.
//
// librespot decides what plays and when; this class only follows: it starts
// the player when the core says "playing" and pauses it on "paused", and it
// hands the system media controls' buttons back to the core.
//
// The AI DJ's lines are spoken by the phone's speech synthesiser and mixed
// into the same stream over the music turned down: the task has one player,
// and an 8.1 phone gives it no second.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include <winrt/Windows.Media.SpeechSynthesis.h>

namespace spotify {

class AudioOutput {
 public:
  // Runs a function on the task's worker thread (AudioHost).
  using Post = std::function<void(std::function<void()>)>;

  static AudioOutput& Get();

  void Start(Post post);
  void OnPlaying();
  void OnPaused();
  void OnStopped();
  // The play button, at once: the output stops or starts here, before the
  // command has gone round librespot's Connect loop (which on a slow network
  // can take seconds).
  void PauseNow();
  void ResumeNow();
  // What is being heard now: the track's serial and the position in it, from
  // the player's own clock and what was handed to it when. False until the
  // player has played something from the current source.
  bool HeardPosition(uint32_t& serial, double& ms);
  bool WantPlaying() const { return wantPlaying_; }
  // Drops everything the player has already taken from the stream. A paused
  // player holds a fraction of a second of the paused track in its own
  // buffers; switching to another track without this plays that first.
  void Reset();
  void SetTrack(std::wstring const& title, std::wstring const& artist,
                std::wstring const& album, std::wstring const& coverUrl);
  // Says one of the DJ's lines in a voice of its language. `lang` is a BCP-47
  // tag ("en-US"). Returns false, and says nothing, when the phone has no
  // voice for that language: a Russian voice reading English is worse than
  // silence.
  bool Speak(std::wstring const& text, std::wstring const& lang);
  // The Spotify Connect volume (0..1), as set from this or another device.
  // Applied at the output, so it is heard at once rather than after what is
  // already buffered.
  void SetVolume(double volume);

 private:
  void CreateSource();
  void OnSampleRequested(winrt::Windows::Media::Core::MediaStreamSourceSampleRequestedEventArgs const& args);
  void WireTransportControls();
  void UpdateStatus(winrt::Windows::Media::MediaPlaybackStatus status);
  void Synthesize(std::wstring text, winrt::Windows::Media::SpeechSynthesis::VoiceInformation voice);
  void ApplyVolume();
  void MixVoice(int16_t* pcm, uint32_t samples);

  Post post_;
  winrt::Windows::Media::Playback::MediaPlayer player_{nullptr};
  winrt::Windows::Media::Core::MediaStreamSource source_{nullptr};
  winrt::Windows::Media::SystemMediaTransportControls smtc_{nullptr};

  int64_t timestamp_ = 0;  // 100 ns units
  std::atomic<bool> wantPlaying_{false};
  std::atomic<int> lastState_{0};
  // Times the core fell behind while playing.
  std::atomic<uint32_t> underruns_{0};
  // Silence until enough has built up again (OnSampleRequested).
  std::atomic<bool> rebuffering_{false};
  std::atomic<uint64_t> sourceGeneration_{0};
  uint64_t lastRecovery_ = 0;
  // What each chunk handed to the player holds, by its timestamp.
  struct Chunk {
    int64_t timestamp;  // 100 ns, the source's timeline
    uint32_t serial;
    uint32_t positionMs;  // of its first sample
    bool sound;           // false: silence (loading, rebuffering)
  };
  std::mutex chunksMutex_;
  std::deque<Chunk> chunks_;
  bool started_ = false;
  double volume_ = 1.0;

  // The DJ's voice, resampled to the stream's format, waiting to be mixed in.
  std::mutex voiceMutex_;
  std::deque<int16_t> voice_;
};

}  // namespace spotify
