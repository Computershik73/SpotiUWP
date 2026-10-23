// LibraryPage.cpp -- the entry points into the user's collection.
#include "pch.h"

#include "../Pages.h"
#include "../Theme.h"
#include "Rows.h"

using namespace winrt;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;

namespace spotify {

namespace t = theme;

namespace {

class LibraryPage : public Page {
 public:
  LibraryPage() {
    root_ = Grid();
    root_.Background(t::BackgroundBrush());
    RowDefinition r0, r1;
    r0.Height(GridLengthHelper::Auto());
    r1.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    root_.RowDefinitions().Append(r0);
    root_.RowDefinitions().Append(r1);
    root_.Children().Append(PageHeader(T(L"Медиатека"), false));

    ListView list;
    list.SelectionMode(ListViewSelectionMode::None);
    list.IsItemClickEnabled(true);
    list.ItemContainerStyle(StretchItemStyle());
    struct Entry {
      wchar_t const* glyph;
      std::wstring title;  // in the app's language, so made here, not once
      wchar_t const* view;
    };
    const Entry entries[] = {
        {t::glyph::HeartFill, T(L"Любимые треки"), L"liked"},
        {t::glyph::Music, T(L"Плейлисты"), L"playlists"},
        // Segoe UI Symbol: a disc, a person, a microphone, a clock, a download.
        {L"\U0001F4BF", T(L"Альбомы"), L"albums"},
        {L"\uE13D", T(L"Исполнители"), L"artists"},
        {L"\uE1D6", T(L"Подкасты"), L"shows"},
        {t::glyph::Music, T(L"Слушать позже"), L"later"},
        {L"\uE121", T(L"Недавно прослушанные"), L"recent"},
        // Plays with no connection at all (core/src/offline.rs).
        {L"\uE118", T(L"Без интернета"), L"offline"},
    };
    for (auto const& e : entries) {
      Grid row;
      // A list item: its container takes the taps around the margin.
      row.Margin(ThicknessHelper::FromLengths(16, 14, 16, 14));
      ColumnDefinition c0, c1;
      c0.Width(GridLengthHelper::FromPixels(40));
      c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
      row.ColumnDefinitions().Append(c0);
      row.ColumnDefinitions().Append(c1);
      auto g = t::Glyph(e.glyph, 22);
      g.HorizontalAlignment(HorizontalAlignment::Left);
      row.Children().Append(g);
      auto label = t::Label(e.title, 17);
      label.VerticalAlignment(VerticalAlignment::Center);
      Grid::SetColumn(label, 1);
      row.Children().Append(label);
      row.Tag(box_value(hstring(e.view)));
      list.Items().Append(row);
    }
    list.ItemClick([](auto const&, ItemClickEventArgs const& e) {
      auto element = e.ClickedItem().try_as<FrameworkElement>();
      if (!element) return;
      std::wstring view(unbox_value_or<hstring>(element.Tag(), L""));
      if (!view.empty()) Shell::Get().Push(MakeListPage(view, L"", L""));
    });
    Grid::SetRow(list, 1);
    root_.Children().Append(list);
  }

  UIElement Root() override { return root_; }

 private:
  Grid root_{nullptr};
};

}  // namespace

std::shared_ptr<Page> MakeLibraryPage() { return std::make_shared<LibraryPage>(); }

}  // namespace spotify
