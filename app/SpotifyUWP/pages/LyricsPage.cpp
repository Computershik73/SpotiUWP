// LyricsPage.cpp -- the words of what is playing, in time with it.
//
// Spotify's lyrics (spclient color-lyrics, provided by Musixmatch and
// others) come line by line with the time each line starts. The line being
// sung is lit and kept a third of the way down the screen; the rest are dim.
// A tap on a line seeks there. Unsynced lyrics are shown as plain text.
// Credit to the provider sits at the bottom, as in the apps.
#include "pch.h"

#include <algorithm>

#include "../Core.h"
#include "../Pages.h"
#include "../Theme.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Input;
using namespace winrt::Windows::UI::Xaml::Media;

namespace spotify {

namespace t = theme;
using namespace json;

namespace {

class LyricsPage : public Page, public std::enable_shared_from_this<LyricsPage> {
 public:
  LyricsPage() {
    root_ = Grid();
    root_.Background(t::BackgroundBrush());
    RowDefinition r0, r1;
    r0.Height(GridLengthHelper::Auto());
    r1.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    root_.RowDefinitions().Append(r0);
    root_.RowDefinitions().Append(r1);

    Grid bar;
    bar.Height(52);
    ColumnDefinition c0, c1;
    c0.Width(GridLengthHelper::Auto());
    c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    bar.ColumnDefinitions().Append(c0);
    bar.ColumnDefinitions().Append(c1);
    bar.Children().Append(t::IconButton(t::glyph::Down, 18, [] { Shell::Get().ShowLyrics(false); }));
    StackPanel heading;
    heading.VerticalAlignment(VerticalAlignment::Center);
    title_ = t::Label(L"", 15, true);
    artist_ = t::Label(L"", 12, false, true);
    heading.Children().Append(title_);
    heading.Children().Append(artist_);
    Grid::SetColumn(heading, 1);
    bar.Children().Append(heading);
    root_.Children().Append(bar);

    scroll_ = ScrollViewer();
    scroll_.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
    lines_ = StackPanel();
    lines_.Padding(ThicknessHelper::FromLengths(24, 16, 24, 48));
    scroll_.Content(lines_);
    Grid::SetRow(scroll_, 1);
    root_.Children().Append(scroll_);

    // Four times a second: a line lasts a couple of seconds, so the light
    // moves on within a quarter of one.
    timer_ = DispatcherTimer();
    timer_.Interval(std::chrono::milliseconds(250));
  }

  void Wire() {
    std::weak_ptr<LyricsPage> weak = shared_from_this();
    timer_.Tick([weak](auto const&, auto const&) {
      if (auto self = weak.lock()) self->Follow();
    });
    token_ = Shell::Get().OnPlayingChanged([weak] {
      if (auto self = weak.lock()) {
        // Another track: its own lyrics.
        if (Shell::Get().Playing().uri != self->uri_) self->Load();
      }
    });
  }

  ~LyricsPage() override { Shell::Get().RemovePlayingListener(token_); }

  UIElement Root() override { return root_; }

  void OnShown() override {
    if (Shell::Get().Playing().uri != uri_ || lineViews_.empty()) Load();
    timer_.Start();
  }

  void OnHidden() override { timer_.Stop(); }

 private:
  void Message(std::wstring const& text) {
    lines_.Children().Clear();
    lineViews_.clear();
    times_.clear();
    auto m = t::Label(text, 16, false, true);
    m.TextWrapping(TextWrapping::Wrap);
    m.Margin(ThicknessHelper::FromLengths(0, 32, 0, 0));
    lines_.Children().Append(m);
  }

  void Load() {
    auto const& p = Shell::Get().Playing();
    uri_ = p.uri;
    title_.Text(p.title);
    artist_.Text(p.artist);
    current_ = -1;
    root_.Background(t::BackgroundBrush());
    if (uri_.empty()) {
      Message(T(L"Сейчас ничего не играет."));
      return;
    }
    if (uri_.rfind(L"spotify:track:", 0) != 0) {
      Message(T(L"Для подкастов текста нет."));
      return;
    }
    Message(T(L"Загрузка текста…"));
    std::weak_ptr<LyricsPage> weak = shared_from_this();
    const std::wstring requested = uri_;
    Core::Get().View(L"lyrics", uri_, [weak, requested](JsonObject const& v) {
      auto self = weak.lock();
      if (!self || self->uri_ != requested) return;
      self->Render(v);
    });
  }

  void Render(JsonObject const& v) {
    if (v.HasKey(L"error")) {
      Message(Num(v, L"status") == 404 ? T(L"Для этого трека текста нет.")
                                       : T(L"Не удалось загрузить текст."));
      return;
    }
    lines_.Children().Clear();
    lineViews_.clear();
    times_.clear();
    synced_ = Bool(v, L"synced");
    // The apps' colour for this track's lyrics, darkened enough for white text.
    if (Has(v, L"background", JsonValueType::Number)) {
      auto argb = static_cast<uint32_t>(static_cast<int64_t>(Num(v, L"background")));
      auto dim = [](uint32_t c) { return static_cast<uint8_t>(((c & 0xFF) * 3) / 5); };
      root_.Background(t::Brush(ColorHelper::FromArgb(255, dim(argb >> 16), dim(argb >> 8), dim(argb))));
    }
    std::weak_ptr<LyricsPage> weak = shared_from_this();
    if (auto lines = Arr(v, L"lines")) {
      for (auto const& item : lines) {
        auto line = item.GetObject();
        auto text = Str(line, L"text");
        // An empty line in synced lyrics is an instrumental pause.
        auto view = t::Label(text.empty() || text == L"♪" ? L"♪" : text, 22, true, synced_);
        view.TextWrapping(TextWrapping::Wrap);
        view.TextTrimming(TextTrimming::None);
        view.Margin(ThicknessHelper::FromLengths(0, 6, 0, 6));
        const double at = Num(line, L"t");
        if (synced_) {
          view.Tapped([at](auto const&, TappedRoutedEventArgs const& e) {
            e.Handled(true);
            Core::Get().Command("seek", static_cast<int64_t>(at));
          });
        }
        lines_.Children().Append(view);
        lineViews_.push_back(view);
        times_.push_back(at);
      }
    }
    auto provider = Str(v, L"provider");
    if (!provider.empty()) {
      auto credit = t::Label(T(L"Текст предоставлен ") + provider, 12, false, true);
      credit.Margin(ThicknessHelper::FromLengths(0, 32, 0, 0));
      lines_.Children().Append(credit);
    }
    if (!synced_) {
      auto note = t::Label(T(L"Текст не синхронизирован с песней."), 12, false, true);
      note.Margin(ThicknessHelper::FromLengths(0, 8, 0, 0));
      lines_.Children().Append(note);
    }
    current_ = -1;
    scroll_.ChangeView(nullptr, 0.0, nullptr, true);
    Follow();
  }

  void Follow() {
    if (!synced_ || times_.empty()) return;
    const double pos = Shell::Get().Playing().CurrentPosition();
    // The last line that has started.
    auto it = std::upper_bound(times_.begin(), times_.end(), pos);
    const int index = static_cast<int>(it - times_.begin()) - 1;
    if (index == current_) return;
    if (current_ >= 0 && current_ < static_cast<int>(lineViews_.size())) {
      lineViews_[current_].Foreground(t::TextDimBrush());
    }
    current_ = index;
    if (index < 0) return;
    auto view = lineViews_[index];
    view.Foreground(t::TextBrush());
    // A third of the way down the screen.
    try {
      auto point = view.TransformToVisual(lines_).TransformPoint(Point{0, 0});
      double target = point.Y - scroll_.ViewportHeight() / 3;
      scroll_.ChangeView(nullptr, std::max(0.0, target), nullptr, false);
    } catch (hresult_error const&) {
    }
  }

  Grid root_{nullptr};
  TextBlock title_{nullptr};
  TextBlock artist_{nullptr};
  ScrollViewer scroll_{nullptr};
  StackPanel lines_{nullptr};
  DispatcherTimer timer_{nullptr};
  std::vector<TextBlock> lineViews_;
  std::vector<double> times_;
  std::wstring uri_;
  bool synced_ = false;
  int current_ = -1;
  int token_ = 0;
};

}  // namespace

std::shared_ptr<Page> MakeLyricsPage() {
  auto page = std::make_shared<LyricsPage>();
  page->Wire();
  return page;
}

}  // namespace spotify
