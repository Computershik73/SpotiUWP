// Rows.h -- one row of any list, from one item of a core view (views.rs):
// tracks and episodes play when tapped, everything else opens.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "../Json.h"

namespace spotify {

// The items of a screen, and what a tap on one of them plays.
struct RowSet {
  std::vector<json::JsonObject> items;
  std::wstring context;  // empty for search results
};

winrt::Windows::UI::Xaml::FrameworkElement MakeRow(json::JsonObject const& item,
                                                   bool showCover);

// Handles a tap on items[index] of `rows`.
void ActivateRow(RowSet const& rows, size_t index);

// Press-and-hold: add to queue, save to Liked, go to the artist.
void ShowRowMenu(winrt::Windows::UI::Xaml::FrameworkElement const& anchor,
                 json::JsonObject const& item);

// The bar at the top of a page: a back button (unless the page is the first
// of its tab) and the title. Defined in ListPage.cpp.
winrt::Windows::UI::Xaml::Controls::Grid PageHeader(std::wstring const& title,
                                                    bool withBack);
// A ListViewItem style whose content fills the row, without the default
// padding and minimum height.
winrt::Windows::UI::Xaml::Style StretchItemStyle();

}  // namespace spotify
