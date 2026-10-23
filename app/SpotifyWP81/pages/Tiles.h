// Tiles.h -- a grid of cover tiles that fits itself to the screen.
//
// The number of columns follows the width the grid actually gets: tiles are
// never narrower than kMinTile view pixels, so a 360-pixel-wide phone in
// portrait shows two, a 412-pixel one three, landscape four or five -- and
// whatever the count, the tiles share the width evenly, so they are never
// much larger than that either. Re-laid out whenever the width changes
// (rotation, the keyboard, a desktop window).
#pragma once

#include <memory>
#include <vector>

#include "../Json.h"
#include "Rows.h"

namespace spotify {

class TileGrid : public std::enable_shared_from_this<TileGrid> {
 public:
  // maxRows 0 shows every item; otherwise only as many rows as that, which
  // is what a home section shows before "Показать все".
  enum class Style {
    Normal,   // cover above the name
    Compact,  // the quick-access tiles at the top of home: a small cover
              // beside the name, two to four to a row
    Feed,     // the chips' feed: large cards with a picture behind, one to a
              // row on a phone, up to four on a wide screen
  };
  static std::shared_ptr<TileGrid> Create(int maxRows, Style style = Style::Normal);

  winrt::Windows::UI::Xaml::FrameworkElement Root() const { return root_; }
  void Append(json::JsonObject const& item);

 private:
  TileGrid(int maxRows, Style style);
  winrt::Windows::UI::Xaml::FrameworkElement MakeCompactTile(json::JsonObject const& item,
                                                             size_t index);
  winrt::Windows::UI::Xaml::FrameworkElement MakeFeedCard(json::JsonObject const& item,
                                                          size_t index);
  void WireTaps(winrt::Windows::UI::Xaml::UIElement const& element, size_t index);
  void Layout(double width);
  winrt::Windows::UI::Xaml::FrameworkElement MakeTile(json::JsonObject const& item, size_t index);

  winrt::Windows::UI::Xaml::Controls::Grid root_{nullptr};
  std::vector<winrt::Windows::UI::Xaml::FrameworkElement> tiles_;
  std::vector<winrt::Windows::UI::Xaml::FrameworkElement> covers_;
  RowSet rows_;
  int maxRows_ = 0;
  Style style_ = Style::Normal;
  int columns_ = 0;
  double width_ = 0;
};

// A section of a screen: its title, "Показать все" when the section can be
// opened on its own, and its tiles.
winrt::Windows::UI::Xaml::FrameworkElement MakeSection(json::JsonObject const& section,
                                                       std::vector<std::shared_ptr<TileGrid>>& keep);

}  // namespace spotify
