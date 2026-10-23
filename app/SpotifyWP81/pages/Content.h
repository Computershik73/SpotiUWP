// Content.h -- the body of any screen the core builds: list rows for
// tracks and episodes, grids of tiles for sections and for collection
// screens (layout "grid").
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "../Json.h"
#include "Rows.h"
#include "Tiles.h"

namespace spotify {

class ContentList : public std::enable_shared_from_this<ContentList> {
 public:
  static std::shared_ptr<ContentList> Create();

  winrt::Windows::UI::Xaml::Controls::StackPanel Root() const { return panel_; }
  void Clear();
  // What a tapped track plays; empty for search results.
  void SetContext(std::wstring const& context) { rows_.context = context; }
  // Every item that is not a track, episode or header goes into one grid.
  void SetGridLayout(bool grid) { gridLayout_ = grid; }
  void Append(json::JsonObject const& item, bool showCover = true);
  // Items that are not headers, which is what a "more" page is offset by.
  int Count() const { return count_; }

 private:
  ContentList();
  winrt::Windows::UI::Xaml::FrameworkElement MakeTappableRow(json::JsonObject const& item,
                                                             size_t index, bool showCover);

  winrt::Windows::UI::Xaml::Controls::StackPanel panel_{nullptr};
  RowSet rows_;
  std::vector<std::shared_ptr<TileGrid>> grids_;
  std::shared_ptr<TileGrid> grid_;
  bool gridLayout_ = false;
  int count_ = 0;
};

}  // namespace spotify
