#include "pch.h"
#include "AudioOutput.h"

#include <inspectable.h>
#include <robuffer.h>

#include <winrt/Windows.Media.SpeechSynthesis.h>

#include <algorithm>
#include <cstring>

#include "../Log.h"
#include "CoreDll.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Media;
using namespace winrt::Windows::Media::Core;
using namespace winrt::Windows::Media::MediaProperties;
using namespace winrt::Windows::Media::Playback;
using namespace winrt::Windows::Storage::Streams;

namespace spotify {
namespace {

constexpr uint32_t kRate = 44100;
constexpr uint32_t kChannels = 2;
// 2048 frames, 46 ms, per sample the player asks for: small enough that
// pausing is prompt, large enough that a phone is not woken up constantly.
constexpr uint32_t kFrames = 2048;
constexpr uint32_t kSamples = kFrames * kChannels;
constexpr uint32_t kBytes = kSamples * sizeof(int16_t);
constexpr int64_t kDuration = int64_t(kFrames) * 10'000'000 / kRate;
// Half a second: how much must be queued again before sound resumes after
// the decoder fell behind.
constexpr uint32_t kRebufferSamples = kRate * kChannels / 2;

uint8_t* BufferData(IBuffer const& buffer) {
  uint8_t* data = nullptr;
  buffer.as<::Windows::Storage::Streams::IBufferByteAccess>()->Buffer(&data);
  return data;
}

uint32_t Le32(uint8_t const* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24); }
uint16_t Le16(uint8_t const* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

CoreDll& Core() { return CoreDll::Get(); }

// Windows 10's IMediaPlayer2, by hand: the Windows Phone 8.1 metadata this is
// built against does not have it. Only its first method is used.
struct __declspec(uuid("3c841218-2123-4fc5-9082-2f883f77bdf5")) IMediaPlayer2Abi : ::IInspectable {
  virtual HRESULT __stdcall get_SystemMediaTransportControls(void** value) = 0;
};

}  // namespace

AudioOutput& AudioOutput::Get() {
  // Never destroyed: the task's process ends without unloading this DLL
  // cleanly, and releasing players and threads from static destructors
  // during that would only crash on the way out.
  static AudioOutput* instance = new AudioOutput;
  return *instance;
}

void AudioOutput::CreateSource() {
  auto props = AudioEncodingProperties::CreatePcm(kRate, kChannels, 16);
  AudioStreamDescriptor descriptor(props);
  source_ = MediaStreamSource(descriptor);
  source_.CanSeek(false);
  // A second of read-ahead: rides out the moments a slow phone does not get
  // round to this source. It costs nothing heard: pausing stops the player
  // at once, a new track or a seek replaces the source (Reset), and the
  // position shown comes from the player's clock, not from what has been
  // handed to it.
  source_.BufferTime(TimeSpan{std::chrono::milliseconds(1000)});
  source_.Starting([](auto const&, MediaStreamSourceStartingEventArgs const& args) {
    args.Request().SetActualStartPosition(TimeSpan{0});
  });
  ++sourceGeneration_;
  source_.SampleRequested(
      [this](MediaStreamSource const& sender, MediaStreamSourceSampleRequestedEventArgs const& args) {
        // A source replaced by Reset may still ask once; it gets nothing
        // (its end), rather than waiting for sound meant for the new one.
        if (sender != source_) return;
        OnSampleRequested(args);
      });
  timestamp_ = 0;
  {
    std::lock_guard<std::mutex> lock(chunksMutex_);
    chunks_.clear();
  }
  rebuffering_ = false;
  player_.SetMediaSource(source_);
}

void AudioOutput::Reset() {
  if (!player_) return;
  try {
    // Pausing first, with wantPlaying_ down, so the state change is not
    // taken for the system interrupting playback.
    const bool resume = wantPlaying_.exchange(false);
    player_.Pause();
    CreateSource();
    if (resume) {
      wantPlaying_ = true;
      player_.Play();
    }
    Log::Write(L"audio: the player's buffer was dropped");
  } catch (hresult_error const& e) {
    Log::Write(L"audio: reset failed", std::wstring(e.message()));
  }
}

void AudioOutput::Start(Post post) {
  if (started_) return;
  started_ = true;
  post_ = std::move(post);
  try {
    player_ = BackgroundMediaPlayer::Current();
    // The source never ends and is started by OnPlaying, never on its own.
    player_.AutoPlay(false);
    CreateSource();
    player_.MediaFailed([this](auto const&, MediaPlayerFailedEventArgs const& e) {
      wchar_t code[16];
      swprintf_s(code, L"%08X", static_cast<uint32_t>(e.ExtendedErrorCode().value));
      Log::Write(L"audio: MediaPlayer failed, error " + std::to_wstring(static_cast<int>(e.Error())) +
                     L", 0x" + code,
                 std::wstring(e.ErrorMessage()));
      // A failed player stays silent until it is given a new source: the
      // music stopped until the next track. A fresh source, and on with the
      // stream -- not more than once every few seconds, in case it is the
      // new source that fails.
      const uint64_t now = ::GetTickCount64();
      if (now - lastRecovery_ < 3000) return;
      lastRecovery_ = now;
      post_([this] {
        try {
          const bool resume = wantPlaying_.load();
          CreateSource();
          if (resume) player_.Play();
          Log::Write(L"audio: recovered with a new source");
        } catch (hresult_error const& err) {
          Log::Write(L"audio: could not recover", std::wstring(err.message()));
        }
      });
    });
    player_.CurrentStateChanged([this](MediaPlayer const& p, auto const&) {
      // The system pauses the player itself for a phone call or another
      // app's audio. librespot has to be told, or it keeps decoding into a
      // queue nobody drains and the position runs away from what was heard.
      // Only a Playing -> Paused step counts: a fresh source goes Opening ->
      // Paused on its own, and that is not an interruption.
      MediaPlayerState state = MediaPlayerState::Closed;
      try {
        state = p.CurrentState();
      } catch (hresult_error const&) {
        return;
      }
      const auto previous = static_cast<MediaPlayerState>(lastState_.exchange(static_cast<int>(state)));
      static const wchar_t* const kNames[] = {L"closed", L"opening", L"buffering", L"playing", L"paused", L"stopped"};
      const int index = static_cast<int>(state);
      Log::Write(std::wstring(L"audio: player ") + (index >= 0 && index < 6 ? kNames[index] : L"?"));
      if (state == MediaPlayerState::Paused && previous == MediaPlayerState::Playing && wantPlaying_) {
        Log::Write(L"audio: the system paused playback, pausing librespot");
        wantPlaying_ = false;
        post_([] { Core().Command("pause"); });
      }
    });
    WireTransportControls();
    Log::Write(L"audio: BackgroundMediaPlayer ready, PCM 44.1 kHz stereo 16-bit");
  } catch (hresult_error const& e) {
    Log::Write(L"audio: could not set up the player", std::wstring(e.message()));
  }
}

void AudioOutput::OnSampleRequested(MediaStreamSourceSampleRequestedEventArgs const& args) {
  auto request = args.Request();
  Buffer buffer(kBytes);
  buffer.Length(kBytes);
  auto* pcm = reinterpret_cast<int16_t*>(BufferData(buffer));
  // A sample that reaches the player after its clock has passed its
  // timestamp is thrown away, and a stall was heard as the music stopping
  // and then jumping ahead. But the player asks well ahead of its clock (all
  // of its read-ahead at once when it starts, then as it drains), and while
  // it is ahead, waiting for real sound costs nothing. So:
  //  - the clock not running yet (opening, a new track, a seek): wait for
  //    sound, up to 4 s;
  //  - running: wait as long as what was handed over lasts, less 300 ms;
  //  - nothing came in that time: silence, and silence again until half a
  //    second has built up (rebuffering) -- a clean pause instead of bits of
  //    sound between bits of silence. Nothing queued is lost.
  //  - librespot has stopped feeding (the end of the queue): what is left
  //    plays out.
  uint32_t got = 0;
  uint32_t serial = 0;
  const uint32_t positionMs = Core().AudioPosition(serial);
  const uint32_t queued = Core().AudioQueued();
  const bool feeding = Core().AudioActive();
  if (rebuffering_ && (queued >= kRebufferSamples || (!feeding && queued > 0))) {
    rebuffering_ = false;
  }
  int64_t budgetMs = 0;
  try {
    if (player_.CurrentState() != MediaPlayerState::Playing) {
      budgetMs = 4000;
    } else {
      const int64_t leadMs = (timestamp_ - player_.Position().count()) / 10'000;
      budgetMs = std::clamp<int64_t>(leadMs - 300, 0, 4000);
    }
  } catch (hresult_error const&) {
  }
  if (!rebuffering_) {
    const uint64_t generation = sourceGeneration_;
    const uint64_t deadline = ::GetTickCount64() + static_cast<uint64_t>(budgetMs);
    while (got < kSamples && generation == sourceGeneration_) {
      const uint64_t now = ::GetTickCount64();
      const uint32_t wait = now >= deadline ? 0 : static_cast<uint32_t>(std::min<uint64_t>(deadline - now, 100));
      const uint32_t more = Core().AudioRead(pcm + got, kSamples - got, wait);
      got += more;
      if (more == 0 && now >= deadline) break;
      // librespot has stopped: the rest will not come.
      if (more == 0 && !Core().AudioActive()) break;
    }
    if (got < kSamples && feeding && wantPlaying_ && generation == sourceGeneration_) {
      rebuffering_ = true;
      const uint32_t n = ++underruns_;
      Log::Write(L"audio: rebuffering #" + std::to_wstring(n) + L", got " + std::to_wstring(got) + L" of " +
                 std::to_wstring(kSamples) + L" after waiting " + std::to_wstring(budgetMs) + L" ms");
    }
  }
  if (got < kSamples) {
    memset(pcm + got, 0, (kSamples - got) * sizeof(int16_t));
  }
  MixVoice(pcm, kSamples);
  {
    std::lock_guard<std::mutex> lock(chunksMutex_);
    chunks_.push_back(Chunk{timestamp_, serial, positionMs, got > 0});
    // A minute and a half of them. The player reads further ahead than its
    // BufferTime says, and the chunk being heard must not be forgotten.
    while (chunks_.size() > 2000) chunks_.pop_front();
  }
  auto sample = MediaStreamSample::CreateFromBuffer(buffer, TimeSpan{timestamp_});
  sample.Duration(TimeSpan{kDuration});
  timestamp_ += kDuration;
  request.Sample(sample);
}

void AudioOutput::MixVoice(int16_t* pcm, uint32_t samples) {
  std::lock_guard<std::mutex> lock(voiceMutex_);
  if (voice_.empty()) return;
  // The music goes down to a quarter while the DJ speaks over it.
  for (uint32_t i = 0; i < samples; ++i) {
    int32_t v = pcm[i] / 4;
    if (!voice_.empty()) {
      v += voice_.front();
      voice_.pop_front();
    }
    pcm[i] = static_cast<int16_t>(std::clamp<int32_t>(v, -32768, 32767));
  }
}

void AudioOutput::OnPlaying() {
  if (!player_) return;
  Core().AudioHold(false);
  wantPlaying_ = true;
  try {
    if (player_.CurrentState() != MediaPlayerState::Playing) player_.Play();
  } catch (hresult_error const& e) {
    Log::Write(L"audio: play failed", std::wstring(e.message()));
  }
  UpdateStatus(MediaPlaybackStatus::Playing);
}

void AudioOutput::PauseNow() {
  if (!player_) return;
  wantPlaying_ = false;
  // librespot goes on decoding until the pause reaches it; the core keeps
  // that instead of throwing it away (see AudioQueue::set_hold).
  Core().AudioHold(true);
  player_.Pause();
  UpdateStatus(MediaPlaybackStatus::Paused);
}

void AudioOutput::ResumeNow() {
  if (!player_) return;
  Core().AudioHold(false);
  wantPlaying_ = true;
  player_.Play();
  UpdateStatus(MediaPlaybackStatus::Playing);
}

bool AudioOutput::HeardPosition(uint32_t& serial, double& ms) {
  if (!player_) return false;
  int64_t clock = 0;
  try {
    clock = player_.Position().count();
  } catch (hresult_error const&) {
    return false;
  }
  std::lock_guard<std::mutex> lock(chunksMutex_);
  // The last chunk that has started playing.
  for (auto it = chunks_.rbegin(); it != chunks_.rend(); ++it) {
    if (it->timestamp > clock) continue;
    if (it == chunks_.rbegin() && chunks_.size() == 1 && !it->sound) return false;
    serial = it->serial;
    const double into = std::min<double>(double(clock - it->timestamp), double(kDuration)) / 10'000.0;
    // Silence (loading, rebuffering) does not move the track on.
    ms = it->positionMs + (it->sound ? into : 0.0);
    return serial != 0;
  }
  return false;
}

void AudioOutput::OnPaused() {
  if (!player_) return;
  // wantPlaying_ first: the state change this causes is ours, not the system
  // taking the audio away.
  wantPlaying_ = false;
  player_.Pause();
  UpdateStatus(MediaPlaybackStatus::Paused);
}

void AudioOutput::OnStopped() {
  if (!player_) return;
  wantPlaying_ = false;
  player_.Pause();
  UpdateStatus(MediaPlaybackStatus::Stopped);
}

bool AudioOutput::Speak(std::wstring const& text, std::wstring const& lang) {
  using namespace winrt::Windows::Media::SpeechSynthesis;
  if (text.empty()) return true;
  // The exact language first (en-US), then any voice of the same language
  // (en-GB, en-IN...). Never the default voice of another language.
  VoiceInformation chosen{nullptr};
  const std::wstring primary = lang.substr(0, lang.find(L'-'));
  try {
    for (auto const& voice : SpeechSynthesizer::AllVoices()) {
      std::wstring l(voice.Language());
      if (_wcsicmp(l.c_str(), lang.c_str()) == 0) {
        chosen = voice;
        break;
      }
      if (!chosen && _wcsicmp(l.substr(0, l.find(L'-')).c_str(), primary.c_str()) == 0) {
        chosen = voice;
      }
    }
  } catch (hresult_error const&) {
  }
  if (!chosen) {
    Log::Write(L"audio: no " + lang + L" voice on this device, the DJ is text only");
    return false;
  }
  post_([this, text, chosen] { Synthesize(text, chosen); });
  return true;
}

// Runs on the worker: the synthesiser's WAV, resampled to the stream's 44.1 kHz
// stereo and queued for MixVoice.
void AudioOutput::Synthesize(std::wstring text, winrt::Windows::Media::SpeechSynthesis::VoiceInformation voiceInfo) {
  using namespace winrt::Windows::Media::SpeechSynthesis;
  try {
    SpeechSynthesizer synth;
    synth.Voice(voiceInfo);
    auto stream = synth.SynthesizeTextToStreamAsync(text).get();
    const uint32_t size = static_cast<uint32_t>(stream.Size());
    Buffer buffer(size);
    auto read = stream.ReadAsync(buffer, size, InputStreamOptions::None).get();
    const uint8_t* d = BufferData(read);
    const uint32_t len = read.Length();
    if (len < 12 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0) {
      Log::Write(L"audio: the DJ's speech is not WAV");
      return;
    }
    uint16_t format = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    const uint8_t* pcm = nullptr;
    uint32_t pcmLen = 0;
    for (uint32_t pos = 12; pos + 8 <= len;) {
      const uint32_t chunk = Le32(d + pos + 4);
      if (memcmp(d + pos, "fmt ", 4) == 0 && pos + 24 <= len) {
        format = Le16(d + pos + 8);
        channels = Le16(d + pos + 10);
        rate = Le32(d + pos + 12);
        bits = Le16(d + pos + 22);
      } else if (memcmp(d + pos, "data", 4) == 0) {
        pcm = d + pos + 8;
        pcmLen = std::min(chunk, len - pos - 8);
        break;
      }
      pos += 8 + chunk + (chunk & 1);
    }
    if (format != 1 || bits != 16 || channels == 0 || rate == 0 || !pcm) {
      Log::Write(L"audio: the DJ's speech is in a format not handled here");
      return;
    }
    const uint32_t frames = pcmLen / (2u * channels);
    auto in = [&](uint32_t frame) {
      if (frame >= frames) frame = frames - 1;
      int32_t sum = 0;
      for (uint16_t c = 0; c < channels; ++c) {
        sum += static_cast<int16_t>(Le16(pcm + 2u * (frame * channels + c)));
      }
      return double(sum) / channels;
    };
    const uint64_t outFrames = uint64_t(frames) * kRate / rate;
    std::vector<int16_t> out;
    out.reserve(static_cast<size_t>(outFrames * kChannels));
    for (uint64_t i = 0; i < outFrames; ++i) {
      const double src = double(i) * rate / kRate;
      const uint32_t i0 = static_cast<uint32_t>(src);
      const double f = src - i0;
      const auto v = static_cast<int16_t>(std::clamp(in(i0) * (1 - f) + in(i0 + 1) * f, -32768.0, 32767.0));
      out.push_back(v);
      out.push_back(v);
    }
    std::lock_guard<std::mutex> lock(voiceMutex_);
    voice_.insert(voice_.end(), out.begin(), out.end());
  } catch (hresult_error const& e) {
    Log::Write(L"audio: the DJ could not be spoken", std::wstring(e.message()));
  }
}

void AudioOutput::SetVolume(double volume) {
  volume_ = std::clamp(volume, 0.0, 1.0);
  ApplyVolume();
}

void AudioOutput::ApplyVolume() {
  if (!player_) return;
  // Connect's 0..1 is a slider position; a cube of it is closer to how loud
  // it sounds than the fraction itself (half-way is about -18 dB).
  try {
    player_.Volume(volume_ * volume_ * volume_);
  } catch (hresult_error const&) {
  }
}

void AudioOutput::WireTransportControls() {
  try {
    // In a Windows Phone 8.1 audio task, the view's controls are the
    // system's: the lock screen and the volume flyout.
    smtc_ = SystemMediaTransportControls::GetForCurrentView();
  } catch (hresult_error const& e) {
    // Windows 10 runs the task with no view at all, and the controls belong
    // to the player (MediaPlayer.SystemMediaTransportControls).
    if (auto player2 = player_.try_as<IMediaPlayer2Abi>()) {
      void* raw = nullptr;
      if (SUCCEEDED(player2->get_SystemMediaTransportControls(&raw)) && raw) {
        smtc_ = SystemMediaTransportControls{raw, take_ownership_from_abi};
        Log::Write(L"audio: the media controls are the player's (Windows 10)");
      }
    }
    if (!smtc_) {
      Log::Write(L"audio: no system media controls", std::wstring(e.message()));
      return;
    }
  }
  smtc_.IsEnabled(true);
  smtc_.IsPlayEnabled(true);
  smtc_.IsPauseEnabled(true);
  smtc_.IsNextEnabled(true);
  smtc_.IsPreviousEnabled(true);
  smtc_.ButtonPressed([this](SystemMediaTransportControls const&,
                             SystemMediaTransportControlsButtonPressedEventArgs const& e) {
    const auto button = e.Button();
    post_([button] {
      switch (button) {
        case SystemMediaTransportControlsButton::Play:
          AudioOutput::Get().ResumeNow();
          Core().Command("play");
          break;
        case SystemMediaTransportControlsButton::Pause:
          AudioOutput::Get().PauseNow();
          Core().Command("pause");
          break;
        case SystemMediaTransportControlsButton::Next:
          Core().Command("next");
          break;
        case SystemMediaTransportControlsButton::Previous:
          Core().Command("prev");
          break;
        default:
          break;
      }
    });
  });
}

void AudioOutput::UpdateStatus(MediaPlaybackStatus status) {
  if (!smtc_) return;
  try {
    smtc_.PlaybackStatus(status);
  } catch (hresult_error const&) {
  }
}

void AudioOutput::SetTrack(std::wstring const& title, std::wstring const& artist,
                           std::wstring const& album, std::wstring const& coverUrl) {
  if (!smtc_) return;
  try {
    auto updater = smtc_.DisplayUpdater();
    updater.Type(MediaPlaybackType::Music);
    auto music = updater.MusicProperties();
    music.Title(title);
    music.Artist(artist);
    // Windows Phone 8.1's music properties have no album title.
    (void)album;
    if (!coverUrl.empty()) {
      updater.Thumbnail(RandomAccessStreamReference::CreateFromUri(Uri(coverUrl)));
    }
    updater.Update();
  } catch (hresult_error const& e) {
    Log::Write(L"audio: media controls update failed", std::wstring(e.message()));
  }
}

}  // namespace spotify
