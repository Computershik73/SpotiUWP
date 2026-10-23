#include "pch.h"
#include "Shell.h"

#include "AudioOutput.h"
#include "Core.h"
#include "LiveTile.h"
#include "Log.h"
#include "Pages.h"
#include "Settings.h"
#include "Theme.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Foundation::Metadata;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Core;
using namespace winrt::Windows::UI::ViewManagement;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Input;
using namespace winrt::Windows::UI::Xaml::Media;

namespace spotify {

namespace t = theme;

double NowPlaying::CurrentPosition() const {
  // What the player is actually sounding, when it knows: the time the
  // events report runs ahead of it by whatever is buffered and loading.
  uint32_t heard = 0;
  double ms = 0;
  const unsigned long long now = ::GetTickCount64();
  if (serial != 0 && AudioOutput::Get().HeardPosition(heard, ms)) {
    if (heard == serial) {
      heardSerial_ = serial;
      heardMs_ = ms;
      heardAt_ = now;
      return durationMs > 0 && ms > durationMs ? durationMs : ms;
    }
    // The last track's tail is still playing: this one has not begun.
    if (heard < serial) return 0;
  }
  // Not readable just now: on from the last reading of this track.
  if (serial != 0 && heardSerial_ == serial && now - heardAt_ < 5000) {
    const double p = heardMs_ + (playing ? double(now - heardAt_) : 0.0);
    return durationMs > 0 && p > durationMs ? durationMs : p;
  }
  if (!playing || positionAt == 0) return positionMs;
  double p = positionMs + double(::GetTickCount64() - positionAt);
  return durationMs > 0 && p > durationMs ? durationMs : p;
}

Shell& Shell::Get() {
  static Shell instance;
  return instance;
}

void Shell::Build() {
  root_ = Grid();
  root_.Background(t::BackgroundBrush());

  mainLayer_ = Grid();
  {
    RowDefinition content;
    content.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    RowDefinition mini;
    mini.Height(GridLengthHelper::Auto());
    RowDefinition tabs;
    tabs.Height(GridLengthHelper::Auto());
    mainLayer_.RowDefinitions().Append(content);
    mainLayer_.RowDefinitions().Append(mini);
    mainLayer_.RowDefinitions().Append(tabs);
  }
  content_ = Border();
  Grid::SetRow(content_, 0);
  mainLayer_.Children().Append(content_);
  BuildMiniPlayer();
  BuildTabBar();
  mainLayer_.Visibility(Visibility::Collapsed);
  root_.Children().Append(mainLayer_);

  overlayLayer_ = Grid();
  root_.Children().Append(overlayLayer_);

  toast_ = t::Label(L"", 14);
  toast_.TextWrapping(TextWrapping::Wrap);
  toast_.Padding(ThicknessHelper::FromLengths(16, 10, 16, 10));
  {
    toastBox_ = Border();
    Border box = toastBox_;
    box.Background(t::ElevatedBrush());
    box.CornerRadius(CornerRadiusHelper::FromUniformRadius(4));
    box.Child(toast_);
    box.Margin(ThicknessHelper::FromLengths(16, 0, 16, 140));
    box.VerticalAlignment(VerticalAlignment::Bottom);
    box.HorizontalAlignment(HorizontalAlignment::Center);
    box.Visibility(Visibility::Collapsed);
    box.IsHitTestVisible(false);
    root_.Children().Append(box);
    toastTimer_ = DispatcherTimer();
    toastTimer_.Interval(std::chrono::milliseconds(3500));
    toastTimer_.Tick([box](auto const&, auto const&) mutable {
      box.Visibility(Visibility::Collapsed);
    });
  }

  stacks_.resize(4);

  // The position between the core's once-a-second updates.
  tick_ = DispatcherTimer();
  tick_.Interval(std::chrono::milliseconds(500));
  tick_.Tick([this](auto const&, auto const&) {
    if (playing_.playing) NotifyPlaying();
  });
  tick_.Start();

  SystemNavigationManager::GetForCurrentView().BackRequested(
      [this](auto const&, BackRequestedEventArgs const& e) {
        if (Back()) e.Handled(true);
      });

  ApplyStatusBar();

  // As gecko-w10m does: on the phone the window keeps the whole display
  // even with UseVisible, and the status bar and the navigation bar are drawn
  // over it. What they cover is the difference between the window and the
  // visible bounds; the root is padded by that, again whenever it changes --
  // the navigation bar hiding and coming back, a rotation.
  try {
    auto view = ApplicationView::GetForCurrentView();
    view.SetDesiredBoundsMode(ApplicationViewBoundsMode::UseVisible);
    // A desktop window may be as narrow as the narrowest phone (480p: 320
    // view pixels); without this it stops at 500.
    view.SetPreferredMinSize(winrt::Windows::Foundation::Size{320, 480});
    view.VisibleBoundsChanged([this](auto const&, auto const&) { ApplyVisibleBounds(); });
  } catch (hresult_error const&) {
  }
  Window::Current().SizeChanged([this](auto const&, auto const&) { ApplyVisibleBounds(); });
  ApplyVisibleBounds();
}

void Shell::ApplyVisibleBounds() {
  try {
    auto view = ApplicationView::GetForCurrentView();
    // A fullscreen page (the sign-in view's video, say) has the bars as an
    // overlay that comes and goes; padding for it would resize the page on
    // every swipe.
    bool fullscreen = false;
    try {
      fullscreen = view.IsFullScreenMode();
    } catch (hresult_error const&) {
    }
    if (fullscreen) {
      root_.Padding(ThicknessHelper::FromUniformLength(0));
      return;
    }
    auto visible = view.VisibleBounds();
    auto window = Window::Current().Bounds();
    // Negative or absurd values mean the two are not comparable; padding
    // nothing is better than padding wrongly.
    auto sane = [](double v) { return v > 0.5 && v < 400 ? v : 0.0; };
    root_.Padding(ThicknessHelper::FromLengths(
        sane(visible.X - window.X), sane(visible.Y - window.Y),
        sane(window.X + window.Width - (visible.X + visible.Width)),
        sane(window.Y + window.Height - (visible.Y + visible.Height))));
  } catch (hresult_error const&) {
  }
}

void Shell::ApplyStatusBar() {
  if (ApiInformation::IsTypePresent(L"Windows.UI.ViewManagement.StatusBar")) {
    try {
      auto status = StatusBar::GetForCurrentView();
      status.BackgroundColor(t::Background());
      status.BackgroundOpacity(1.0);
      status.ForegroundColor(t::Text());
    } catch (hresult_error const&) {
    }
  }
  try {
    auto title = ApplicationView::GetForCurrentView().TitleBar();
    title.BackgroundColor(t::Background());
    title.ButtonBackgroundColor(t::Background());
    title.ForegroundColor(t::Text());
  } catch (hresult_error const&) {
  }
}

void Shell::BuildMiniPlayer() {
  miniPlayer_ = Grid();
  miniPlayer_.Background(t::ElevatedBrush());
  miniPlayer_.Height(60);
  {
    ColumnDefinition cover;
    cover.Width(GridLengthHelper::Auto());
    ColumnDefinition text;
    text.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    ColumnDefinition button;
    button.Width(GridLengthHelper::Auto());
    miniPlayer_.ColumnDefinitions().Append(cover);
    miniPlayer_.ColumnDefinitions().Append(text);
    miniPlayer_.ColumnDefinitions().Append(button);
  }
  miniCover_ = Border();
  miniCover_.Width(48);
  miniCover_.Height(48);
  miniCover_.Margin(ThicknessHelper::FromLengths(6, 6, 10, 6));
  Grid::SetColumn(miniCover_, 0);
  miniPlayer_.Children().Append(miniCover_);

  StackPanel text;
  text.VerticalAlignment(VerticalAlignment::Center);
  miniTitle_ = t::Label(L"", 14, true);
  miniArtist_ = t::Label(L"", 12, false, true);
  text.Children().Append(miniTitle_);
  text.Children().Append(miniArtist_);
  Grid::SetColumn(text, 1);
  miniPlayer_.Children().Append(text);

  Button play = t::IconButton(t::glyph::Play, 22, [] { Shell::Get().TogglePlay(); });
  miniPlayGlyph_ = play.Content().as<TextBlock>();
  play.Margin(ThicknessHelper::FromLengths(0, 0, 6, 0));
  Grid::SetColumn(play, 2);
  miniPlayer_.Children().Append(play);

  miniProgress_ = ProgressBar();
  miniProgress_.Height(2);
  miniProgress_.MinHeight(2);
  miniProgress_.Minimum(0);
  miniProgress_.Maximum(1000);
  miniProgress_.Foreground(t::TextBrush());
  miniProgress_.Background(t::Brush(ColorHelper::FromArgb(60, 255, 255, 255)));
  miniProgress_.VerticalAlignment(VerticalAlignment::Bottom);
  Grid::SetColumnSpan(miniProgress_, 3);
  miniPlayer_.Children().Append(miniProgress_);

  // The cover and the titles open the player; the button is only a button.
  auto open = [this](auto const&, TappedRoutedEventArgs const& e) {
    e.Handled(true);
    ShowNowPlaying(true);
  };
  text.Background(t::Brush(ColorHelper::FromArgb(0, 0, 0, 0)));
  text.Tapped(open);
  miniCover_.Tapped(open);
  miniPlayer_.Visibility(Visibility::Collapsed);
  Grid::SetRow(miniPlayer_, 1);
  mainLayer_.Children().Append(miniPlayer_);
}

void Shell::BuildTabBar() {
  Grid bar;
  bar.Background(t::SurfaceBrush());
  const wchar_t* glyphs[] = {t::glyph::Home, t::glyph::Search, t::glyph::Library,
                             t::glyph::Settings};
  const std::wstring names[] = {T(L"Главная"), T(L"Поиск"), T(L"Медиатека"), T(L"Настройки")};
  for (int i = 0; i < 4; ++i) {
    ColumnDefinition c;
    c.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    bar.ColumnDefinitions().Append(c);
    Button b;
    StackPanel stack;
    stack.Children().Append(t::Glyph(glyphs[i], 20));
    auto label = t::Label(names[i], 11);
    label.HorizontalAlignment(HorizontalAlignment::Center);
    stack.Children().Append(label);
    b.Content(stack);
    b.HorizontalAlignment(HorizontalAlignment::Stretch);
    b.Background(t::Brush(ColorHelper::FromArgb(0, 0, 0, 0)));
    b.BorderThickness(ThicknessHelper::FromUniformLength(0));
    b.Padding(ThicknessHelper::FromLengths(0, 6, 0, 4));
    b.Click([this, i](auto const&, auto const&) { SelectTab(i); });
    Grid::SetColumn(b, i);
    bar.Children().Append(b);
    tabButtons_.push_back(b);
  }
  Grid::SetRow(bar, 2);
  mainLayer_.Children().Append(bar);
}

void Shell::Start() {
  auto localState = std::wstring(
      winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path());
  std::wstring error;
  if (!Core::Get().Load(error)) {
    ShowLogin(T(L"Не удалось загрузить ядро librespot.\n") + error +
              T(L"\nПодробности в spotify.log."));
    return;
  }
  auto settings = Settings::Load();
  if (!Core::Get().Init(localState, settings.ToJson())) {
    ShowLogin(T(L"Ядро librespot не запустилось. Подробности в spotifycore.log."));
    return;
  }
  Core::Get().Subscribe([this](std::wstring const& kind, json::JsonObject const& p) {
    OnCoreEvent(kind, p);
  });
  AudioOutput::Get().Start();

  if (Core::Get().HasStoredCredentials()) {
    Log::Write(L"shell: stored credentials found, connecting");
    ShowMain();
    Core::Get().LoginStored();
  } else {
    ShowLogin();
  }
}

void Shell::ShowLogin(std::wstring const& message) {
  signedIn_ = false;
  mainLayer_.Visibility(Visibility::Collapsed);
  if (loginPage_) HideOverlay(loginPage_->Root());
  loginPage_ = MakeLoginPage(message);
  ShowOverlay(loginPage_->Root());
}

void Shell::ShowMain() {
  if (loginPage_) {
    HideOverlay(loginPage_->Root());
    loginPage_.reset();
  }
  mainLayer_.Visibility(Visibility::Visible);
  if (!mainBuilt_) {
    mainBuilt_ = true;
    stacks_[0] = {MakeListPage(L"home", L"", T(L"Главная"))};
    stacks_[1] = {MakeSearchPage()};
    stacks_[2] = {MakeLibraryPage()};
    stacks_[3] = {MakeSettingsPage()};
    SelectTab(0);
  }
}

void Shell::ShowOverlay(UIElement const& element) {
  uint32_t index;
  if (!overlayLayer_.Children().IndexOf(element, index)) {
    overlayLayer_.Children().Append(element);
  }
}

void Shell::HideOverlay(UIElement const& element) {
  uint32_t index;
  if (overlayLayer_.Children().IndexOf(element, index)) {
    overlayLayer_.Children().RemoveAt(index);
  }
}

// Right after sign-in, before the user wonders why nothing plays: librespot
// gets no audio for an account Spotify does not count as Premium.
void Shell::ShowNotPremium(std::wstring const& product) {
  Log::Write(L"account: not Premium", product);
  try {
    ContentDialog dialog;
    dialog.Title(box_value(hstring(T(L"Музыка не будет играть"))));
    TextBlock body;
    body.TextWrapping(TextWrapping::Wrap);
    body.Text(F(L"Spotify сообщает, что у этого аккаунта нет подписки Premium (тип аккаунта — "
                L"«{0}»). С таким тарифом сторонние клиенты Spotify, в том числе это "
                L"приложение, не могут воспроизводить музыку. Главная, поиск и медиатека "
                L"работают.",
                {product.empty() ? std::wstring(L"?") : product}));
    dialog.Content(body);
    dialog.PrimaryButtonText(T(L"Понятно"));
    dialog.ShowAsync();
  } catch (hresult_error const& e) {
    // Only one ContentDialog may be open at a time.
    Log::Write(L"account: dialog failed", std::wstring(e.message()));
    Toast(T(L"Spotify Free — воспроизведение через librespot требует Premium"), 10000);
  }
}

void Shell::Toast(std::wstring const& text, int milliseconds) {
  toast_.Text(text);
  toastBox_.Visibility(Visibility::Visible);
  toastTimer_.Stop();
  toastTimer_.Interval(std::chrono::milliseconds(milliseconds));
  toastTimer_.Start();
}

void Shell::ShowTop() {
  auto& stack = stacks_[tab_];
  if (stack.empty()) return;
  content_.Child(stack.back()->Root());
  stack.back()->OnShown();
  for (size_t i = 0; i < tabButtons_.size(); ++i) {
    auto panel = tabButtons_[i].Content().as<StackPanel>();
    for (auto const& child : panel.Children()) {
      child.as<TextBlock>().Foreground(int(i) == tab_ ? t::TextBrush() : t::TextDimBrush());
    }
  }
}

void Shell::SelectTab(int tab) {
  if (tab == tab_ && content_.Child()) {
    // A second tap on the current tab goes back to its first page.
    auto& stack = stacks_[tab_];
    if (stack.size() > 1) stack.resize(1);
  }
  tab_ = tab;
  ShowTop();
}

void Shell::Push(std::shared_ptr<Page> page) {
  if (nowPlayingShown_) ShowNowPlaying(false);
  stacks_[tab_].push_back(std::move(page));
  ShowTop();
}

bool Shell::Back() {
  if (lyricsShown_) {
    ShowLyrics(false);
    return true;
  }
  if (nowPlayingShown_) {
    ShowNowPlaying(false);
    return true;
  }
  auto& stack = stacks_[tab_];
  if (stack.size() > 1) {
    stack.pop_back();
    ShowTop();
    return true;
  }
  if (tab_ != 0 && signedIn_) {
    SelectTab(0);
    return true;
  }
  return false;
}

void Shell::Open(std::wstring const& kind, std::wstring const& uri,
                 std::wstring const& title) {
  if (kind == L"link") {
    // "view:liked" and the like: a screen of the core's own.
    std::wstring view = uri.rfind(L"view:", 0) == 0 ? uri.substr(5) : uri;
    Push(MakeListPage(view, L"", title));
    return;
  }
  Push(MakeListPage(kind, uri, title));
}

void Shell::ShowNowPlaying(bool show) {
  if (show == nowPlayingShown_) return;
  nowPlayingShown_ = show;
  if (show) {
    if (!nowPlayingPage_) nowPlayingPage_ = MakeNowPlayingPage();
    ShowOverlay(nowPlayingPage_->Root());
    nowPlayingPage_->OnShown();
  } else if (nowPlayingPage_) {
    HideOverlay(nowPlayingPage_->Root());
  }
}

void Shell::TogglePlay() {
  if (playing_.uri.empty()) return;
  // Where it stands now, before the state changes under the position.
  playing_.positionMs = playing_.CurrentPosition();
  playing_.positionAt = ::GetTickCount64();
  if (playing_.playing) {
    AudioOutput::Get().PauseNow();
    Core::Get().Command("pause");
    playing_.playing = false;
  } else {
    AudioOutput::Get().ResumeNow();
    Core::Get().Command("play");
    playing_.playing = true;
  }
  NotifyPlaying();
}

void Shell::ShowLyrics(bool show) {
  if (show == lyricsShown_) return;
  lyricsShown_ = show;
  if (show) {
    if (!lyricsPage_) lyricsPage_ = MakeLyricsPage();
    ShowOverlay(lyricsPage_->Root());
    lyricsPage_->OnShown();
  } else if (lyricsPage_) {
    lyricsPage_->OnHidden();
    HideOverlay(lyricsPage_->Root());
  }
}

int Shell::OnPlayingChanged(std::function<void()> listener) {
  int token = nextListener_++;
  listeners_.emplace_back(token, std::move(listener));
  return token;
}

void Shell::RemovePlayingListener(int token) {
  listeners_.erase(std::remove_if(listeners_.begin(), listeners_.end(),
                                  [token](auto const& p) { return p.first == token; }),
                   listeners_.end());
}

void Shell::NotifyPlaying() {
  UpdateMiniPlayer();
  auto copy = listeners_;
  for (auto& [token, listener] : copy) listener();
}

void Shell::UpdateMiniPlayer() {
  if (playing_.uri.empty()) {
    miniPlayer_.Visibility(Visibility::Collapsed);
    return;
  }
  miniPlayer_.Visibility(Visibility::Visible);
  miniTitle_.Text(playing_.title);
  miniArtist_.Text(playing_.loading ? T(L"Загрузка…") : playing_.artist);
  miniPlayGlyph_.Text(playing_.playing ? t::glyph::Pause : t::glyph::Play);
  if (lastCover_ != playing_.coverSmall) {
    lastCover_ = playing_.coverSmall;
    miniCover_.Child(t::Cover(playing_.coverSmall, 48));
  }
  miniProgress_.Value(playing_.durationMs > 0
                          ? 1000.0 * playing_.CurrentPosition() / playing_.durationMs
                          : 0);
}

void Shell::OnCoreEvent(std::wstring const& kind, json::JsonObject const& p) {
  using namespace json;
  if (kind == L"session") {
    auto state = Str(p, L"state");
    Log::Write(L"session: " + state);
    if (state == L"connected") {
      signedIn_ = true;
      username_ = Str(p, L"username");
      ShowMain();
      // The first screen may have been asked for before there was any token.
      auto& home = stacks_[0];
      if (!home.empty()) home.front()->OnShown();
    } else if (state == L"not_premium") {
      if (!notPremiumShown_) {
        notPremiumShown_ = true;
        ShowNotPremium(Str(p, L"product"));
      }
    } else if (state == L"auth_failed") {
      ShowLogin(T(L"Spotify отклонил сохранённый вход. Войдите заново.\n") +
                Str(p, L"message"));
    } else if (state == L"logged_out") {
      playing_ = NowPlaying{};
      NotifyPlaying();
      AudioOutput::Get().OnStopped();
      tile::Clear();
      stacks_.assign(4, {});
      mainBuilt_ = false;
      ShowLogin();
    } else if (state == L"offline") {
      if (signedIn_) Toast(T(L"Нет связи со Spotify, переподключение…"));
      else if (loginPage_) ShowLogin(T(L"Нет связи со Spotify: ") + Str(p, L"message"));
    }
  } else if (kind == L"track") {
    // The user moved to another track: what the player buffered of the old
    // one must not be heard first. A track played into from the end of the
    // last one (gapless) keeps it.
    if (!Bool(p, L"continues") && !playing_.uri.empty() && Str(p, L"uri") != playing_.uri &&
        !resetSincePause_) {
      resetSincePause_ = true;
      AudioOutput::Get().Reset();
    }
    playing_.uri = Str(p, L"uri");
    playing_.serial = static_cast<uint32_t>(Num(p, L"serial"));
    playing_.title = Str(p, L"title");
    playing_.artist = Str(p, L"artist");
    playing_.artistUri = Str(p, L"artist_uri");
    playing_.album = Str(p, L"album");
    playing_.cover = Str(p, L"cover");
    playing_.coverSmall = Str(p, L"cover_small", playing_.cover);
    playing_.durationMs = Num(p, L"duration_ms");
    playing_.positionMs = 0;
    playing_.positionAt = ::GetTickCount64();
    AudioOutput::Get().SetTrack(playing_.title, playing_.artist, playing_.album,
                                playing_.coverSmall);
    // The Start tile shows it too.
    tile::ShowTrack(playing_.title, playing_.artist, playing_.album, playing_.coverSmall);
    NotifyPlaying();
  } else if (kind == L"state") {
    auto state = Str(p, L"state");
    if (state == L"loading" && !Bool(p, L"continues") && !resetSincePause_) {
      resetSincePause_ = true;
      AudioOutput::Get().Reset();
    }
    playing_.positionMs = Num(p, L"position_ms", playing_.positionMs);
    playing_.positionAt = ::GetTickCount64();
    playing_.loading = state == L"loading";
    if (state == L"playing") {
      playing_.playing = true;
      resetSincePause_ = false;
      AudioOutput::Get().OnPlaying();
    } else if (state == L"paused") {
      playing_.playing = false;
      resetSincePause_ = false;
      AudioOutput::Get().OnPaused();
    } else if (state == L"stopped") {
      playing_.playing = false;
      resetSincePause_ = false;
      AudioOutput::Get().OnStopped();
    }
    NotifyPlaying();
  } else if (kind == L"position") {
    // After a seek, the player's read-ahead is of the old position.
    if (Bool(p, L"seeked")) AudioOutput::Get().Reset();
    playing_.positionMs = Num(p, L"position_ms");
    playing_.positionAt = ::GetTickCount64();
    NotifyPlaying();
  } else if (kind == L"modes") {
    if (p.HasKey(L"shuffle")) playing_.shuffle = Bool(p, L"shuffle");
    if (p.HasKey(L"repeat_context")) playing_.repeatContext = Bool(p, L"repeat_context");
    if (p.HasKey(L"repeat_track")) playing_.repeatTrack = Bool(p, L"repeat_track");
    NotifyPlaying();
  } else if (kind == L"volume") {
    playing_.volume = static_cast<int>(Num(p, L"volume", 65535));
    AudioOutput::Get().SetVolume(playing_.volume / 65535.0);
    NotifyPlaying();
  } else if (kind == L"controller") {
    playing_.controller = Str(p, L"name");
    NotifyPlaying();
  } else if (kind == L"unavailable") {
    Toast(Str(p, L"message") == L"dj"
              ? T(L"DJ недоступен: Spotify не включил его для вашего аккаунта.")
              : T(L"Этот трек недоступен для воспроизведения"),
          6000);
  } else if (kind == L"dj") {
    if (Str(p, L"state") == L"starting") Toast(T(L"DJ подбирает музыку для вас…"));
    if (Str(p, L"state") == L"playing" && Bool(p, L"generic")) {
      Toast(T(L"DJ не включён Spotify для вашего аккаунта: вместо персональной подборки "
            L"сервер отдаёт общую. Официальные приложения в этом случае DJ не открывают."),
            9000);
    }
  } else if (kind == L"narration") {
    // The DJ's line: on screen, and spoken if the user wants the voice.
    auto text = Str(p, L"text");
    Toast(L"DJ: " + text, 9000);
    if (Settings::Load().djVoice &&
        !AudioOutput::Get().Speak(text, Str(p, L"lang", L"en-US")) && !toldNoVoice_) {
      toldNoVoice_ = true;
      Toast(T(L"Для голоса DJ нужен английский голос: Параметры → Время и язык → Речь. "
            L"Пока реплики только текстом."),
            9000);
    }
  }
}

}  // namespace spotify
