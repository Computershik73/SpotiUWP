// Shell.h -- the app's frame: a stack of pages per tab, the mini player and
// the tab bar, plus the full-screen layers (sign-in, now playing, lyrics)
// that go over all of it.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Json.h"

namespace spotify {

class Page {
 public:
  virtual ~Page() = default;
  virtual winrt::Windows::UI::Xaml::UIElement Root() = 0;
  // Called every time the page comes to the front.
  virtual void OnShown() {}
  // Called when a full-screen page is put away.
  virtual void OnHidden() {}
};

// What is playing, as the core last described it.
struct NowPlaying {
  std::wstring uri;
  std::wstring title;
  std::wstring artist;
  std::wstring artistUri;
  std::wstring album;
  std::wstring cover;
  std::wstring coverSmall;
  double durationMs = 0;
  double positionMs = 0;
  // GetTickCount64 when positionMs was last set, for interpolation.
  unsigned long long positionAt = 0;
  bool playing = false;
  bool loading = false;
  bool shuffle = false;
  bool repeatContext = false;
  bool repeatTrack = false;
  int volume = 65535;
  std::wstring controller;
  // The track's serial in the audio stream (core/src/audio.rs), to tell
  // its sound from the last track's tail.
  uint32_t serial = 0;

  double CurrentPosition() const;

 private:
  // The last position read from the player's clock, to carry on from when
  // it cannot be read for a moment, rather than jump to librespot's.
  mutable uint32_t heardSerial_ = 0;
  mutable double heardMs_ = 0;
  mutable unsigned long long heardAt_ = 0;
};

class Shell {
 public:
  static Shell& Get();

  winrt::Windows::UI::Xaml::UIElement Root() const { return frame_; }
  void Build();

  // Called once the window exists: starts the audio task, where the core
  // runs, and decides between the sign-in screen and the library once it
  // answers.
  void Start();

  void Push(std::shared_ptr<Page> page);
  bool Back();
  void SelectTab(int tab);

  // Opens whatever a row stands for: a playlist, an album, an artist...
  void Open(std::wstring const& kind, std::wstring const& uri,
            std::wstring const& title = {});

  void ShowNowPlaying(bool show);
  // The lyrics of what is playing, over everything else.
  void ShowLyrics(bool show);
  // The play/pause button: the output reacts at once, librespot follows.
  void TogglePlay();
  void ShowLogin(std::wstring const& message = {});
  void ShowMain();
  void ShowOverlay(winrt::Windows::UI::Xaml::UIElement const& element);
  void HideOverlay(winrt::Windows::UI::Xaml::UIElement const& element);
  void Toast(std::wstring const& text, int milliseconds = 3500);
  // Copies the logs (the app's, the audio task's, the core's) to
  // Pictures\Spotify logs, which a phone shows over USB, and says how it went.
  void CopyLogs();

  NowPlaying const& Playing() const { return playing_; }
  // Page-level listeners for playback changes; returns a token.
  int OnPlayingChanged(std::function<void()> listener);
  void RemovePlayingListener(int token);

  bool SignedIn() const { return signedIn_; }
  std::wstring const& Username() const { return username_; }

 private:
  void BuildMiniPlayer();
  void BuildTabBar();
  void ShowTop();
  void OnCoreEvent(std::wstring const& kind, json::JsonObject const& payload);
  void OnReady(json::JsonObject const& payload);
  void NotifyPlaying();
  void UpdateMiniPlayer();
  void ApplyStatusBar();
  // Keeps everything clear of the phone's status bar and navigation bar,
  // which can come and go (the bar hides on a swipe on some phones).
  void ApplyVisibleBounds();

  // The window's content: padded clear of the status bar and navigation bar
  // (a Grid has no padding on Windows Phone 8.1), around root_.
  winrt::Windows::UI::Xaml::Controls::Border frame_{nullptr};
  winrt::Windows::UI::Xaml::Controls::Grid root_{nullptr};
  // Shown until the audio task answers.
  winrt::Windows::UI::Xaml::Controls::ProgressRing waiting_{nullptr};
  bool ready_ = false;
  winrt::Windows::UI::Xaml::Controls::Grid mainLayer_{nullptr};
  // Every page of every tab's stack, in one cell, one of them visible
  // (shown_). Pages stay in the tree until they are dropped: taking a long,
  // scrolled page out of the tree and putting it back made the phone tear
  // down and rebuild all of it, and the home screen came back blank until
  // the next tab switch.
  winrt::Windows::UI::Xaml::Controls::Grid pages_{nullptr};
  winrt::Windows::UI::Xaml::UIElement shown_{nullptr};
  void Drop(std::shared_ptr<Page> const& page);
  winrt::Windows::UI::Xaml::Controls::Grid overlayLayer_{nullptr};
  winrt::Windows::UI::Xaml::Controls::Grid miniPlayer_{nullptr};
  winrt::Windows::UI::Xaml::Controls::Border miniCover_{nullptr};
  winrt::Windows::UI::Xaml::Controls::TextBlock miniTitle_{nullptr};
  winrt::Windows::UI::Xaml::Controls::TextBlock miniArtist_{nullptr};
  winrt::Windows::UI::Xaml::Controls::TextBlock miniPlayGlyph_{nullptr};
  winrt::Windows::UI::Xaml::Controls::ProgressBar miniProgress_{nullptr};
  winrt::Windows::UI::Xaml::Controls::TextBlock toast_{nullptr};
  winrt::Windows::UI::Xaml::Controls::Border toastBox_{nullptr};
  winrt::Windows::UI::Xaml::DispatcherTimer toastTimer_{nullptr};
  winrt::Windows::UI::Xaml::DispatcherTimer tick_{nullptr};
  std::vector<winrt::Windows::UI::Xaml::Controls::Button> tabButtons_;

  std::vector<std::vector<std::shared_ptr<Page>>> stacks_;
  int tab_ = 0;
  std::shared_ptr<Page> loginPage_;
  std::shared_ptr<Page> nowPlayingPage_;
  bool nowPlayingShown_ = false;
  std::shared_ptr<Page> lyricsPage_;
  bool lyricsShown_ = false;
  bool signedIn_ = false;
  bool mainBuilt_ = false;
  // The account is not Premium: said once per run, not on every reconnect.
  bool notPremiumShown_ = false;
  void ShowNotPremium(std::wstring const& product);
  std::wstring username_;
  std::wstring lastCover_;

  NowPlaying playing_;
  std::vector<std::pair<int, std::function<void()>>> listeners_;
  int nextListener_ = 1;
};

}  // namespace spotify
