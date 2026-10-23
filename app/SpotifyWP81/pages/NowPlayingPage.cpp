// NowPlayingPage.cpp -- the full-screen player.
#include "pch.h"

#include "../Core.h"
#include "../Pages.h"
#include "../Theme.h"

using namespace winrt;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Controls::Primitives;
using namespace winrt::Windows::UI::Xaml::Input;

namespace spotify {

namespace t = theme;

namespace {

class NowPlayingPage : public Page {
 public:
  NowPlayingPage() {
    root_ = Grid();
    root_.Background(t::BackgroundBrush());
    RowDefinition bar, cover, info, seek, controls, footer;
    bar.Height(GridLengthHelper::Auto());
    cover.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    info.Height(GridLengthHelper::Auto());
    seek.Height(GridLengthHelper::Auto());
    controls.Height(GridLengthHelper::Auto());
    footer.Height(GridLengthHelper::Auto());
    for (auto const& r : {bar, cover, info, seek, controls, footer}) {
      root_.RowDefinitions().Append(r);
    }

    Grid top;
    top.Height(52);
    auto down = t::IconButton(t::glyph::Down, 18, [] { Shell::Get().ShowNowPlaying(false); });
    down.HorizontalAlignment(HorizontalAlignment::Left);
    top.Children().Append(down);
    auto heading = t::Label(T(L"Сейчас играет"), 13, true, true);
    heading.HorizontalAlignment(HorizontalAlignment::Center);
    heading.VerticalAlignment(VerticalAlignment::Center);
    top.Children().Append(heading);
    // The words of the song, in time with it.
    HyperlinkButton lyrics;
    lyrics.Content(box_value(T(L"Текст")));
    lyrics.Foreground(t::TextBrush());
    lyrics.FontSize(14);
    lyrics.HorizontalAlignment(HorizontalAlignment::Right);
    lyrics.VerticalAlignment(VerticalAlignment::Center);
    lyrics.Margin(ThicknessHelper::FromLengths(0, 0, 12, 0));
    lyrics.Click([](auto const&, auto const&) { Shell::Get().ShowLyrics(true); });
    top.Children().Append(lyrics);
    root_.Children().Append(top);

    // The cover takes whatever square fits in the row left over by the rest.
    coverArea_ = Grid();
    coverArea_.Margin(ThicknessHelper::FromLengths(24, 8, 24, 16));
    Grid::SetRow(coverArea_, 1);
    root_.Children().Append(coverArea_);
    coverHost_ = Border();
    coverHost_.HorizontalAlignment(HorizontalAlignment::Center);
    coverHost_.VerticalAlignment(VerticalAlignment::Center);
    coverArea_.Children().Append(coverHost_);
    coverArea_.SizeChanged([this](auto const&, auto const&) { FitCover(); });

    // Title and artist, and beside them the heart: in "Любимые треки" or not,
    // a tap to change it -- as in every Spotify app.
    Grid info_row;
    info_row.Margin(ThicknessHelper::FromLengths(24, 0, 12, 8));
    ColumnDefinition i0, i1;
    i0.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    i1.Width(GridLengthHelper::Auto());
    info_row.ColumnDefinitions().Append(i0);
    info_row.ColumnDefinitions().Append(i1);
    StackPanel info_panel;
    title_ = t::Label(L"", 22, true);
    artist_ = t::Label(L"", 15, false, true);
    info_panel.Children().Append(title_);
    info_panel.Children().Append(artist_);
    info_row.Children().Append(info_panel);
    like_ = t::IconButton(t::glyph::Heart, 24, [this] { ToggleLike(); });
    like_.VerticalAlignment(VerticalAlignment::Center);
    like_.Visibility(Visibility::Collapsed);
    Grid::SetColumn(like_, 1);
    info_row.Children().Append(like_);
    artist_.Tapped([](auto const&, auto const&) {
      auto const& p = Shell::Get().Playing();
      if (!p.artistUri.empty()) Shell::Get().Open(L"artist", p.artistUri, p.artist);
    });
    Grid::SetRow(info_row, 2);
    root_.Children().Append(info_row);

    Grid seekGrid;
    seekGrid.Margin(ThicknessHelper::FromLengths(24, 0, 24, 0));
    RowDefinition s0, s1;
    s0.Height(GridLengthHelper::Auto());
    s1.Height(GridLengthHelper::Auto());
    seekGrid.RowDefinitions().Append(s0);
    seekGrid.RowDefinitions().Append(s1);
    slider_ = Slider();
    slider_.Minimum(0);
    slider_.Maximum(1);
    slider_.IsThumbToolTipEnabled(false);
    slider_.Foreground(t::AccentBrush());
    seekGrid.Children().Append(slider_);
    elapsed_ = t::Label(L"0:00", 12, false, true);
    remaining_ = t::Label(L"0:00", 12, false, true);
    remaining_.HorizontalAlignment(HorizontalAlignment::Right);
    Grid::SetRow(elapsed_, 1);
    Grid::SetRow(remaining_, 1);
    seekGrid.Children().Append(elapsed_);
    seekGrid.Children().Append(remaining_);
    // A seek is sent when the finger lets go, not for every step of the drag.
    // The slider marks pointer events handled itself, hence handledEventsToo.
    slider_.AddHandler(UIElement::PointerPressedEvent(),
                       box_value(PointerEventHandler([this](auto const&, auto const&) { dragging_ = true; })),
                       true);
    slider_.AddHandler(UIElement::PointerReleasedEvent(),
                       box_value(PointerEventHandler([this](auto const&, auto const&) { Seek(); })),
                       true);
    slider_.AddHandler(UIElement::PointerCaptureLostEvent(),
                       box_value(PointerEventHandler([this](auto const&, auto const&) { Seek(); })),
                       true);
    slider_.ValueChanged([this](auto const&, RangeBaseValueChangedEventArgs const& e) {
      if (dragging_) elapsed_.Text(t::FormatTime(e.NewValue()));
    });
    Grid::SetRow(seekGrid, 3);
    root_.Children().Append(seekGrid);

    Grid buttons;
    buttons.Margin(ThicknessHelper::FromLengths(12, 4, 12, 4));
    // The play button's column is as wide as the button; the other four
    // share the rest. Five equal columns were narrower than the disc on a
    // 360 px wide phone, and cut it in half.
    for (int i = 0; i < 5; ++i) {
      ColumnDefinition c;
      c.Width(i == 2 ? GridLengthHelper::Auto()
                     : GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
      buttons.ColumnDefinitions().Append(c);
    }
    shuffle_ = t::IconButton(t::glyph::Shuffle, 18, [] {
      Core::Get().Command("shuffle", Shell::Get().Playing().shuffle ? 0 : 1);
    });
    auto prev = t::IconButton(t::glyph::Previous, 24, [] { Core::Get().Command("prev"); });
    play_ = t::IconButton(t::glyph::Play, 30, [] { Shell::Get().TogglePlay(); });
    {
      // The play button stands out: a white disc with a dark glyph.
      Border disc;
      disc.Width(60);
      disc.Height(60);
      disc.CornerRadius(CornerRadiusHelper::FromUniformRadius(30));
      disc.Background(t::TextBrush());
      auto glyph = play_.Content().as<TextBlock>();
      glyph.Foreground(t::BackgroundBrush());
      play_.Content(nullptr);
      disc.Child(glyph);
      play_.Content(disc);
      play_.Padding(ThicknessHelper::FromUniformLength(0));
      play_.Margin(ThicknessHelper::FromLengths(8, 0, 8, 0));
      playGlyph_ = glyph;
    }
    auto next = t::IconButton(t::glyph::Next, 24, [] { Core::Get().Command("next"); });
    repeat_ = t::IconButton(t::glyph::Repeat, 18, [] {
      // Off -> repeat the context -> repeat the track -> off.
      auto const& p = Shell::Get().Playing();
      if (p.repeatTrack) {
        Core::Get().Command("repeat_track", 0);
        Core::Get().Command("repeat", 0);
      } else if (p.repeatContext) {
        Core::Get().Command("repeat_track", 1);
      } else {
        Core::Get().Command("repeat", 1);
      }
    });
    FrameworkElement all[] = {shuffle_, prev, play_, next, repeat_};
    for (int i = 0; i < 5; ++i) {
      all[i].HorizontalAlignment(HorizontalAlignment::Center);
      Grid::SetColumn(all[i], i);
      buttons.Children().Append(all[i]);
    }
    Grid::SetRow(buttons, 4);
    root_.Children().Append(buttons);

    // No volume slider: the phone's volume keys are the volume. Spotify
    // Connect's volume, set from another device, is applied to the output
    // by the audio task (audio/AudioOutput.cpp, SetVolume).
    controller_ = t::Label(L"", 12, false, true);
    controller_.HorizontalAlignment(HorizontalAlignment::Center);
    controller_.Margin(ThicknessHelper::FromLengths(0, 0, 0, 0));
    StackPanel bottom;
    bottom.Children().Append(controller_);
    bottom.Margin(ThicknessHelper::FromLengths(0, 0, 0, 16));
    Grid::SetRow(bottom, 5);
    root_.Children().Append(bottom);

    token_ = Shell::Get().OnPlayingChanged([this] { Update(); });
  }

  ~NowPlayingPage() override { Shell::Get().RemovePlayingListener(token_); }

  UIElement Root() override { return root_; }
  void OnShown() override { Update(); }

 private:
  void FitCover() {
    double w = coverArea_.ActualWidth();
    double h = coverArea_.ActualHeight();
    if (w <= 0 || h <= 0) return;
    double size = std::max(64.0, std::min(w, h));
    if (std::abs(size - coverSize_) > 1) {
      coverSize_ = size;
      shownCover_.clear();
      Update();
    }
  }

  // What the server says of the track now playing; the heart shows nothing
  // until it has said.
  void LoadLike(std::wstring const& uri) {
    likeUri_ = uri;
    liked_ = false;
    likeKnown_ = false;
    ShowLike();
    if (uri.rfind(L"spotify:track:", 0) != 0) return;
    std::weak_ptr<bool> alive = alive_;
    Core::Get().View(L"liked_state", uri, [this, alive, uri](json::JsonObject const& v) {
      if (alive.expired() || uri != likeUri_ || v.HasKey(L"error")) return;
      liked_ = json::Bool(v, L"liked");
      likeKnown_ = true;
      ShowLike();
    });
  }

  void ShowLike() {
    like_.Visibility(likeKnown_ ? Visibility::Visible : Visibility::Collapsed);
    auto glyph = like_.Content().as<TextBlock>();
    glyph.Text(liked_ ? t::glyph::HeartFill : t::glyph::Heart);
    glyph.Foreground(liked_ ? t::AccentBrush() : t::TextBrush());
  }

  void ToggleLike() {
    if (!likeKnown_ || likeUri_.empty()) return;
    const bool remove = liked_;
    // At once, as the apps do; put back if the server says no.
    liked_ = !liked_;
    ShowLike();
    std::weak_ptr<bool> alive = alive_;
    const std::wstring uri = likeUri_;
    Core::Get().LibraryWrite(L"collection", uri, remove, [this, alive, uri, remove](json::JsonObject const& r) {
      const bool failed = r.HasKey(L"error");
      Shell::Get().Toast(failed ? T(L"Не удалось изменить «Любимые треки»")
                                : remove ? T(L"Убрано из «Любимых треков»")
                                         : T(L"Добавлено в «Любимые треки»"));
      if (failed && !alive.expired() && uri == likeUri_) {
        liked_ = remove;
        ShowLike();
      }
    });
  }

  void Seek() {
    if (!dragging_) return;
    dragging_ = false;
    Core::Get().Command("seek", static_cast<int64_t>(slider_.Value()));
  }

  void Update() {
    auto const& p = Shell::Get().Playing();
    title_.Text(p.title.empty() ? T(L"Ничего не играет") : p.title);
    artist_.Text(p.loading ? T(L"Загрузка…") : p.artist);
    playGlyph_.Text(p.playing ? t::glyph::Pause : t::glyph::Play);
    if (p.uri != likeUri_) LoadLike(p.uri);
    if (p.cover != shownCover_ && coverSize_ > 0) {
      shownCover_ = p.cover;
      coverHost_.Child(t::Cover(p.cover, coverSize_));
    }
    if (!dragging_) {
      double pos = p.CurrentPosition();
      slider_.Maximum(p.durationMs > 0 ? p.durationMs : 1);
      slider_.Value(pos);
      elapsed_.Text(t::FormatTime(pos));
      remaining_.Text(L"-" + t::FormatTime(p.durationMs - pos));
    }
    shuffle_.Content().as<TextBlock>().Foreground(p.shuffle ? t::AccentBrush()
                                                            : t::TextBrush());
    auto repeat = repeat_.Content().as<TextBlock>();
    repeat.Text(p.repeatTrack ? t::glyph::RepeatOne : t::glyph::Repeat);
    repeat.Foreground(p.repeatContext || p.repeatTrack ? t::AccentBrush() : t::TextBrush());
    controller_.Text(p.controller.empty() ? L"" : T(L"Управляет: ") + p.controller);
  }

  Grid root_{nullptr};
  Grid coverArea_{nullptr};
  Border coverHost_{nullptr};
  TextBlock title_{nullptr};
  TextBlock artist_{nullptr};
  Slider slider_{nullptr};
  TextBlock elapsed_{nullptr};
  TextBlock remaining_{nullptr};
  Button shuffle_{nullptr};
  Button play_{nullptr};
  TextBlock playGlyph_{nullptr};
  Button repeat_{nullptr};
  TextBlock controller_{nullptr};
  Button like_{nullptr};
  std::wstring likeUri_;
  bool liked_ = false;
  bool likeKnown_ = false;
  // Replies from the core may come after the page is gone.
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  std::wstring shownCover_;
  double coverSize_ = 0;
  bool dragging_ = false;
  int token_ = 0;
};

}  // namespace

std::shared_ptr<Page> MakeNowPlayingPage() { return std::make_shared<NowPlayingPage>(); }

}  // namespace spotify
