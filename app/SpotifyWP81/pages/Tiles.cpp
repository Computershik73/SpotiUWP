#include "pch.h"
#include "Tiles.h"

#include <algorithm>
#include <cmath>

#include "../Pages.h"
#include "../Shell.h"
#include "../Theme.h"

#include <winrt/Windows.UI.Xaml.Shapes.h>

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Input;
using namespace winrt::Windows::UI::Xaml::Media;
using namespace winrt::Windows::UI::Xaml::Media::Imaging;

namespace spotify {

namespace t = theme;
using namespace json;

namespace {

// The narrowest a tile may be, in view pixels, and the gap between tiles.
constexpr double kMinTile = 100;
constexpr double kGap = 12;
constexpr double kSidePadding = 16;
constexpr int kMaxColumns = 8;

double RawPixelsPerViewPixel() {
  static double scale = 0;
  if (scale == 0) {
    scale = 1;
    try {
      scale = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView()
                  .RawPixelsPerViewPixel();
    } catch (...) {
    }
  }
  return scale;
}

}  // namespace

std::shared_ptr<TileGrid> TileGrid::Create(int maxRows, Style style) {
  auto grid = std::shared_ptr<TileGrid>(new TileGrid(maxRows, style));
  std::weak_ptr<TileGrid> weak = grid;
  grid->root_.SizeChanged([weak](auto const&, SizeChangedEventArgs const& e) {
    if (auto self = weak.lock()) self->Layout(e.NewSize().Width);
  });
  return grid;
}

TileGrid::TileGrid(int maxRows, Style style) : maxRows_(maxRows), style_(style) {
  root_ = Grid();
  // Grid.ColumnSpacing arrived in Windows 10 1809; here the gaps are tile margins,
  // half a gap each side, with the grid's own margin short by as much.
  root_.Margin(ThicknessHelper::FromLengths(kSidePadding - kGap / 2, 4, kSidePadding - kGap / 2, 0));
}

void TileGrid::WireTaps(UIElement const& element, size_t index) {
  std::weak_ptr<TileGrid> weak = weak_from_this();
  element.Tapped([weak, index](auto const&, TappedRoutedEventArgs const& e) {
    auto self = weak.lock();
    if (!self) return;
    e.Handled(true);
    ActivateRow(self->rows_, index);
  });
  element.RightTapped([weak, index](IInspectable const& sender, RightTappedRoutedEventArgs const& e) {
    auto self = weak.lock();
    if (!self) return;
    e.Handled(true);
    ShowRowMenu(sender.as<FrameworkElement>(), self->rows_.items[index]);
  });
}

// A feed card, as the apps' Music and Podcasts chips show them: the label
// above ("Для тебя"), then a tall card with the item's large picture behind,
// darkened at the top and bottom; the cover and name at the top, what it is
// under the name, and the artists (or the episode's summary) at the bottom.
FrameworkElement TileGrid::MakeFeedCard(JsonObject const& item, size_t index) {
  StackPanel outer;
  outer.Margin(ThicknessHelper::FromLengths(kGap / 2, 0, kGap / 2, kGap + 8));
  auto label = t::Label(Str(item, L"label"), 13, false, true);
  label.Margin(ThicknessHelper::FromLengths(0, 0, 0, 6));
  outer.Children().Append(label);

  Grid card;
  card.Background(t::ElevatedBrush());
  auto background = Str(item, L"background", Str(item, L"image"));
  if (!background.empty()) {
    try {
      Image img;
      img.Stretch(Stretch::UniformToFill);
      BitmapImage bmp;
      bmp.DecodePixelWidth(static_cast<int>(360 * RawPixelsPerViewPixel()));
      bmp.DecodePixelType(DecodePixelType::Physical);
      t::LoadImage(bmp, background, Str(item, L"image_fallback", Str(item, L"image")));
      img.Source(bmp);
      card.Children().Append(img);
    } catch (hresult_error const&) {
    }
  }
  // Legible text on any picture: dark at the top and the bottom.
  {
    Windows::UI::Xaml::Shapes::Rectangle shade;
    LinearGradientBrush g;
    g.StartPoint(Point{0, 0});
    g.EndPoint(Point{0, 1});
    auto stop = [&](uint8_t alpha, double offset) {
      GradientStop s;
      s.Color(ColorHelper::FromArgb(alpha, 0, 0, 0));
      s.Offset(offset);
      g.GradientStops().Append(s);
    };
    stop(170, 0.0);
    stop(40, 0.45);
    stop(40, 0.6);
    stop(190, 1.0);
    shade.Fill(g);
    card.Children().Append(shade);
  }

  Grid content;
  content.Margin(ThicknessHelper::FromUniformLength(14));
  RowDefinition top, middle, bottom;
  top.Height(GridLengthHelper::Auto());
  middle.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
  bottom.Height(GridLengthHelper::Auto());
  content.RowDefinitions().Append(top);
  content.RowDefinitions().Append(middle);
  content.RowDefinitions().Append(bottom);

  Grid head;
  ColumnDefinition c0, c1;
  c0.Width(GridLengthHelper::Auto());
  c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
  head.ColumnDefinitions().Append(c0);
  head.ColumnDefinitions().Append(c1);
  auto cover = t::Cover(Str(item, L"image"), 64, Str(item, L"kind") == L"artist",
                        Str(item, L"image_fallback"));
  cover.VerticalAlignment(VerticalAlignment::Top);
  head.Children().Append(cover);
  StackPanel names;
  names.Margin(ThicknessHelper::FromLengths(12, 0, 0, 0));
  auto title = t::Label(Str(item, L"title"), 20, true);
  title.TextWrapping(TextWrapping::Wrap);
  title.TextTrimming(TextTrimming::CharacterEllipsis);
  title.MaxLines(3);
  names.Children().Append(title);
  auto what = Str(item, L"what");
  if (!what.empty()) {
    auto w = t::Label(what, 12, false, true);
    w.Margin(ThicknessHelper::FromLengths(0, 2, 0, 0));
    names.Children().Append(w);
  }
  Grid::SetColumn(names, 1);
  head.Children().Append(names);
  content.Children().Append(head);

  auto description = Str(item, L"description");
  if (!description.empty()) {
    auto d = t::Label(description, 13, true);
    d.TextWrapping(TextWrapping::Wrap);
    d.MaxLines(3);
    Grid::SetRow(d, 2);
    content.Children().Append(d);
  }
  card.Children().Append(content);
  outer.Children().Append(card);
  covers_.push_back(card);
  WireTaps(outer, index);
  return outer;
}

// A quick-access tile: the cover square on the left, the name beside it,
// on a lighter panel -- the top of the apps' home.
FrameworkElement TileGrid::MakeCompactTile(JsonObject const& item, size_t index) {
  constexpr double kHeight = 56;
  Grid tile;
  tile.Height(kHeight);
  tile.Background(t::ElevatedBrush());
  tile.Margin(ThicknessHelper::FromLengths(kGap / 2, 0, kGap / 2, 8));
  ColumnDefinition c0, c1;
  c0.Width(GridLengthHelper::Auto());
  c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
  tile.ColumnDefinitions().Append(c0);
  tile.ColumnDefinitions().Append(c1);
  auto cover = t::Cover(Str(item, L"image"), kHeight, Str(item, L"kind") == L"artist",
                        Str(item, L"image_fallback"));
  tile.Children().Append(cover);
  auto title = t::Label(Str(item, L"title"), 13, true);
  title.TextWrapping(TextWrapping::Wrap);
  title.MaxLines(2);
  title.VerticalAlignment(VerticalAlignment::Center);
  title.Margin(ThicknessHelper::FromLengths(10, 0, 8, 0));
  Grid::SetColumn(title, 1);
  tile.Children().Append(title);

  WireTaps(tile, index);
  return tile;
}

FrameworkElement TileGrid::MakeTile(JsonObject const& item, size_t index) {
  StackPanel tile;
  tile.Background(t::Brush(ColorHelper::FromArgb(0, 0, 0, 0)));
  tile.Margin(ThicknessHelper::FromLengths(kGap / 2, 0, kGap / 2, kGap + 4));
  auto kind = Str(item, L"kind");

  // The cover: square, as wide as the tile; decoded once at a size that
  // stays sharp at every width a tile can have on a phone.
  BitmapImage bmp{nullptr};
  auto url = Str(item, L"image");
  if (!url.empty()) {
    try {
      bmp = BitmapImage();
      bmp.DecodePixelWidth(static_cast<int>(200 * RawPixelsPerViewPixel()));
      bmp.DecodePixelType(DecodePixelType::Physical);
      t::LoadImage(bmp, url, Str(item, L"image_fallback"));
    } catch (hresult_error const&) {
      bmp = nullptr;
    }
  }
  FrameworkElement shown{nullptr};
  if (kind == L"artist") {
    // Round, as artists are in every Spotify client. An ellipse filled with
    // the picture (Border's corner radius does not clip its child on 8.1 or
    // 1703), over a grey one: a picture that never loads leaves its brush
    // empty, and without the grey the tile would be a hole.
    Grid round;
    Windows::UI::Xaml::Shapes::Ellipse back;
    back.Fill(t::ElevatedBrush());
    round.Children().Append(back);
    if (bmp) {
      Windows::UI::Xaml::Shapes::Ellipse picture;
      ImageBrush brush;
      brush.ImageSource(bmp);
      brush.Stretch(Stretch::UniformToFill);
      picture.Fill(brush);
      round.Children().Append(picture);
    }
    shown = round;
  } else {
    Grid cover;
    cover.Background(t::ElevatedBrush());
    cover.Children().Append(t::Glyph(t::glyph::Music, 36, true));
    if (bmp) {
      Image img;
      img.Stretch(Stretch::UniformToFill);
      img.Source(bmp);
      cover.Children().Append(img);
    }
    shown = cover;
  }
  tile.Children().Append(shown);
  covers_.push_back(shown);

  auto title = t::Label(Str(item, L"title"), 13, true);
  title.Margin(ThicknessHelper::FromLengths(0, 6, 0, 0));
  title.TextWrapping(TextWrapping::Wrap);
  title.MaxLines(2);
  if (kind == L"artist") title.TextAlignment(TextAlignment::Center);
  tile.Children().Append(title);
  auto subtitle = Str(item, L"subtitle");
  if (!subtitle.empty()) {
    auto sub = t::Label(subtitle, 12, false, true);
    sub.TextWrapping(TextWrapping::Wrap);
    sub.MaxLines(2);
    if (kind == L"artist") sub.TextAlignment(TextAlignment::Center);
    tile.Children().Append(sub);
  }

  WireTaps(tile, index);
  return tile;
}

void TileGrid::Append(JsonObject const& item) {
  size_t index = rows_.items.size();
  rows_.items.push_back(item);
  FrameworkElement tile{nullptr};
  switch (style_) {
    case Style::Compact:
      tile = MakeCompactTile(item, index);
      covers_.push_back(nullptr);
      break;
    case Style::Feed:
      tile = MakeFeedCard(item, index);  // records its card in covers_
      break;
    default:
      tile = MakeTile(item, index);
      break;
  }
  tiles_.push_back(tile);
  root_.Children().Append(tile);
  if (width_ > 0) Layout(width_);
}

void TileGrid::Layout(double width) {
  if (width <= 0) return;
  width_ = width;
  // Compact tiles need room for a name: 160 view pixels at least, and never
  // more than four to a row however wide the screen.
  int columns = 0;
  switch (style_) {
    case Style::Compact:
      columns = std::clamp(static_cast<int>(std::floor(width / (160 + kGap))), 2, 4);
      break;
    case Style::Feed:
      // A card wants 250 view pixels: one on a phone held upright.
      columns = std::clamp(static_cast<int>(std::floor(width / (250 + kGap))), 1, 4);
      break;
    default:
      columns = std::clamp(static_cast<int>(std::floor(width / (kMinTile + kGap))), 2, kMaxColumns);
      break;
  }
  const double side = width / columns - kGap;

  if (columns != columns_) {
    columns_ = columns;
    root_.ColumnDefinitions().Clear();
    for (int c = 0; c < columns; ++c) {
      ColumnDefinition def;
      def.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
      root_.ColumnDefinitions().Append(def);
    }
  }
  const int count = static_cast<int>(tiles_.size());
  const int rows = (count + columns - 1) / columns;
  const int shownRows = maxRows_ > 0 ? std::min(rows, maxRows_) : rows;
  root_.RowDefinitions().Clear();
  for (int r = 0; r < shownRows; ++r) {
    RowDefinition def;
    def.Height(GridLengthHelper::Auto());
    root_.RowDefinitions().Append(def);
  }
  for (int i = 0; i < count; ++i) {
    auto const& tile = tiles_[i];
    const int row = i / columns;
    if (row >= shownRows) {
      tile.Visibility(Visibility::Collapsed);
      continue;
    }
    tile.Visibility(Visibility::Visible);
    Grid::SetRow(tile, row);
    Grid::SetColumn(tile, i % columns);
    if (auto cover = covers_[i]) {
      if (style_ == Style::Feed) {
        // Taller than wide, as the apps' cards; not a whole phone screen.
        cover.Height(std::min(side * 1.25, 520.0));
      } else {
        cover.Width(side);
        cover.Height(side);
      }
    }
  }
}

FrameworkElement MakeSection(JsonObject const& section, std::vector<std::shared_ptr<TileGrid>>& keep) {
  StackPanel panel;
  auto title = Str(section, L"title");
  auto uri = Str(section, L"uri");
  auto items = Arr(section, L"items");
  const bool openable = !uri.empty();

  if (Str(section, L"layout") == L"feed") {
    auto grid = TileGrid::Create(0, TileGrid::Style::Feed);
    grid->Root().Margin(ThicknessHelper::FromLengths(10, 16, 10, 4));
    if (items) {
      for (auto const& v : items) grid->Append(v.GetObject());
    }
    panel.Children().Append(grid->Root());
    keep.push_back(grid);
    return panel;
  }
  if (Str(section, L"layout") == L"shortcuts") {
    auto grid = TileGrid::Create(0, TileGrid::Style::Compact);
    grid->Root().Margin(ThicknessHelper::FromLengths(10, 8, 10, 4));
    if (items) {
      for (auto const& v : items) grid->Append(v.GetObject());
    }
    panel.Children().Append(grid->Root());
    keep.push_back(grid);
    return panel;
  }

  if (!title.empty() || openable) {
    Grid head;
    head.Margin(ThicknessHelper::FromLengths(16, 20, 8, 6));
    ColumnDefinition c0, c1;
    c0.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    c1.Width(GridLengthHelper::Auto());
    head.ColumnDefinitions().Append(c0);
    head.ColumnDefinitions().Append(c1);
    // "Только для тебя," small above the name, as the apps set it; and the
    // section's explanation under the title when it has one.
    StackPanel titles;
    titles.VerticalAlignment(VerticalAlignment::Center);
    auto eyebrow = Str(section, L"eyebrow");
    if (!eyebrow.empty()) titles.Children().Append(t::Label(eyebrow, 12, false, true));
    auto label = t::Label(title, 20, true);
    label.TextWrapping(TextWrapping::Wrap);
    label.TextTrimming(TextTrimming::None);
    titles.Children().Append(label);
    auto subtitle = Str(section, L"subtitle");
    if (!subtitle.empty()) {
      auto sub = t::Label(subtitle, 12, false, true);
      sub.TextWrapping(TextWrapping::Wrap);
      titles.Children().Append(sub);
    }
    head.Children().Append(titles);
    if (openable) {
      HyperlinkButton all;
      all.Content(box_value(T(L"Показать все")));
      all.Foreground(t::TextDimBrush());
      all.FontSize(13);
      all.VerticalAlignment(VerticalAlignment::Center);
      all.Click([uri, title](auto const&, auto const&) {
        Shell::Get().Push(MakeListPage(L"section", uri, title));
      });
      Grid::SetColumn(all, 1);
      head.Children().Append(all);
    }
    panel.Children().Append(head);
  }

  // Two rows of a section that can be opened in full; all of one that cannot.
  auto grid = TileGrid::Create(openable ? 2 : 0);
  if (items) {
    for (auto const& v : items) grid->Append(v.GetObject());
  }
  panel.Children().Append(grid->Root());
  keep.push_back(grid);
  return panel;
}

}  // namespace spotify
