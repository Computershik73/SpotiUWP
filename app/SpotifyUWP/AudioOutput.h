// AudioOutput.h -- where librespot's PCM becomes sound.
//
// A MediaPlayer playing a MediaStreamSource that never ends, fed from the
// core's audio queue. Of the audio APIs a UWP app has on Windows 10 Mobile,
// MediaPlayer is the one the phone keeps running with the screen off and the
// app in the background (with the backgroundMediaPlayback capability), and
// the one the lock screen and the volume flyout's media controls attach to.
//
// librespot decides what plays and when; this class only follows: it starts
// the MediaPlayer when the core says "playing" and pauses it on "paused", and
// it hands the system media controls' buttons back to the core.
//
// It also speaks the AI DJ's lines, with the phone's speech synthesiser,
// over the music turned down.
#pragma once

#include <deque>
#include <mutex>

#include <atomic>
#include <cstdint>
#include <string>

#include <winrt/Windows.Media.SpeechSynthesis.h>

namespace spotify {

class AudioOutput {
 public:
  static AudioOutput& Get();

  void Start();
  void OnPlaying();
  void OnPaused();
  void OnStopped();
  // The play button, at once: the output stops or starts here, before the
  // command has gone round librespot's Connect loop (which on a slow
  // network can take seconds).
  void PauseNow();
  void ResumeNow();
  // What is being heard now: the track's serial and the position in it,
  // from the player's own clock and what was handed to it when. False
  // until the player has played something from the current source.
  bool HeardPosition(uint32_t& serial, double& ms);
  // Drops everything the MediaPlayer has already taken from the stream. A
  // paused player holds a fraction of a second of the paused track in its
  // own buffers; switching to another track without this plays that first.
  void Reset();
  void SetTrack(std::wstring const& title, std::wstring const& artist,
                std::wstring const& album, std::wstring const& coverUrl);
  // Says one of the DJ's lines in a voice of its language. `lang` is a
  // BCP-47 tag ("en-US"). Returns false, and says nothing, when the phone
  // has no voice for that language: a Russian voice reading English is
  // worse than silence.
  bool Speak(std::wstring const& text, std::wstring const& lang);
  // The Spotify Connect volume (0..1), as set from this or another device.
  // Applied at the output, so it is heard at once rather than after what is
  // already buffered.
  void SetVolume(double volume);

 private:
  void CreateSource();
  void OnSampleRequested(
      winrt::Windows::Media::Core::MediaStreamSourceSampleRequestedEventArgs const& args);
  void WireTransportControls();
  void UpdateStatus(winrt::Windows::Media::MediaPlaybackStatus status);
  winrt::fire_and_forget SpeakAsync(std::wstring text,
                                    winrt::Windows::Media::SpeechSynthesis::VoiceInformation voice);

  winrt::Windows::Media::Playback::MediaPlayer player_{nullptr};
  winrt::Windows::Media::Core::MediaStreamSource source_{nullptr};
  winrt::Windows::Media::SystemMediaTransportControls smtc_{nullptr};
  winrt::Windows::Media::Playback::MediaPlayer voice_{nullptr};

  int64_t timestamp_ = 0;  // 100 ns units
  std::atomic<bool> wantPlaying_{false};
  std::atomic<int> lastState_{0};
  // Times the core fell behind while playing.
  std::atomic<uint32_t> underruns_{0};
  // Silence until enough has built up again (OnSampleRequested).
  std::atomic<bool> rebuffering_{false};
  std::atomic<uint64_t> sourceGeneration_{0};
  winrt::Windows::UI::Core::CoreDispatcher dispatcher_{nullptr};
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
  bool ducked_ = false;  // the DJ is speaking
  void ApplyVolume();
};

}  // namespace spotify
