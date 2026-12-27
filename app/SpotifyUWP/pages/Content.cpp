#include "pch.h"
#include "Content.h"

#include "../Theme.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Input;

namespace spotify {

namespace t = theme;
using namespace json;

std::shared_ptr<ContentList> ContentList::Create() {
  return std::shared_ptr<ContentList>(new ContentList());
}

ContentList::ContentList() { panel_ = StackPanel(); }

void ContentList::Clear() {
  panel_.Children().Clear();
  rows_.items.clear();
  grids_.clear();
  grid_.reset();
  count_ = 0;
}

FrameworkElement ContentList::MakeTappableRow(JsonObject const& item, size_t index,
                                              bool showCover) {
  auto row = MakeRow(item, showCover);
  auto kind = Str(item, L"kind");
  if (kind == L"header") return row;
  auto panel = row.try_as<Panel>();
  std::weak_ptr<ContentList> weak = weak_from_this();
  // A pressed row lights up, as list items do on the phone.
  if (panel) {
    auto lit = [panel](bool on) {
      panel.Background(on ? t::ElevatedBrush()
                          : t::Brush(ColorHelper::FromArgb(0, 0, 0, 0)));
    };
    panel.PointerPressed([lit](auto const&, auto const&) { lit(true); });
    panel.PointerReleased([lit](auto const&, auto const&) { lit(false); });
    panel.PointerExited([lit](auto const&, auto const&) { lit(false); });
    panel.PointerCaptureLost([lit](auto const&, auto const&) { lit(false); });
  }
  row.Tapped([weak, index](auto const&, TappedRoutedEventArgs const& e) {
    auto self = weak.lock();
    if (!self) return;
    e.Handled(true);
    ActivateRow(self->rows_, index);
  });
  row.RightTapped([weak, index](IInspectable const& sender, RightTappedRoutedEventArgs const& e) {
    auto self = weak.lock();
    if (!self) return;
    e.Handled(true);
    ShowRowMenu(sender.as<FrameworkElement>(), self->rows_.items[index]);
  });
  return row;
}

void ContentList::Append(JsonObject const& item, bool showCover) {
  auto kind = Str(item, L"kind");
  if (kind == L"section") {
    panel_.Children().Append(MakeSection(item, grids_));
    return;
  }
  if (kind != L"header") ++count_;
  if (gridLayout_ && kind != L"track" && kind != L"episode" && kind != L"header") {
    if (!grid_) {
      grid_ = TileGrid::Create(0);
      grid_->Root().Margin(ThicknessHelper::FromLengths(10, 8, 10, 0));
      panel_.Children().Append(grid_->Root());
      grids_.push_back(grid_);
    }
    grid_->Append(item);
    return;
  }
  size_t index = rows_.items.size();
  rows_.items.push_back(item);
  panel_.Children().Append(MakeTappableRow(item, index, showCover));
}

}  // namespace spotify
