// SearchPage.cpp -- a search box and the core's "search" view under it.
#include "pch.h"

#include "../Core.h"
#include "../Pages.h"
#include "../Theme.h"
#include "Content.h"
#include "Rows.h"

using namespace winrt;
using namespace winrt::Windows::System;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Input;

namespace spotify {

namespace t = theme;
using namespace json;

namespace {

class SearchPage : public Page, public std::enable_shared_from_this<SearchPage> {
 public:
  SearchPage() {
    root_ = Grid();
    root_.Background(t::BackgroundBrush());
    RowDefinition r0, r1, r2;
    r0.Height(GridLengthHelper::Auto());
    r1.Height(GridLengthHelper::Auto());
    r2.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    root_.RowDefinitions().Append(r0);
    root_.RowDefinitions().Append(r1);
    root_.RowDefinitions().Append(r2);
    root_.Children().Append(PageHeader(T(L"Поиск"), false));

    box_ = TextBox();
    box_.PlaceholderText(T(L"Исполнители, треки, альбомы"));
    box_.Margin(ThicknessHelper::FromLengths(16, 0, 16, 8));
    box_.FontSize(16);
    box_.IsSpellCheckEnabled(false);
    {
      // The on-screen keyboard shows a search key for this scope.
      InputScope scope;
      InputScopeName name;
      name.NameValue(InputScopeNameValue::Search);
      scope.Names().Append(name);
      box_.InputScope(scope);
    }
    Grid::SetRow(box_, 1);
    root_.Children().Append(box_);

    list_ = ScrollViewer();
    list_.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
    content_ = ContentList::Create();
    list_.Content(content_->Root());
    Grid::SetRow(list_, 2);
    root_.Children().Append(list_);

    hint_ = t::Label(T(L"Найдите любимую музыку"), 15, false, true);
    hint_.HorizontalAlignment(HorizontalAlignment::Center);
    hint_.VerticalAlignment(VerticalAlignment::Center);
    Grid::SetRow(hint_, 2);
    root_.Children().Append(hint_);

    // Typing pauses of 600 ms start a search; Enter starts one at once.
    debounce_ = DispatcherTimer();
    debounce_.Interval(std::chrono::milliseconds(600));
  }

  void Wire() {
    std::weak_ptr<SearchPage> weak = shared_from_this();
    debounce_.Tick([weak](auto const&, auto const&) {
      if (auto self = weak.lock()) {
        self->debounce_.Stop();
        self->Search();
      }
    });
    box_.TextChanged([weak](auto const&, auto const&) {
      if (auto self = weak.lock()) {
        self->debounce_.Stop();
        self->debounce_.Start();
      }
    });
    box_.KeyDown([weak](auto const&, KeyRoutedEventArgs const& e) {
      if (e.Key() != VirtualKey::Enter) return;
      if (auto self = weak.lock()) {
        self->debounce_.Stop();
        self->Search();
        // Put the keyboard away so the results can be seen.
        try {
          winrt::Windows::UI::ViewManagement::InputPane::GetForCurrentView().TryHide();
        } catch (...) {
        }
      }
    });
  }

  UIElement Root() override { return root_; }

 private:
  void Search() {
    std::wstring q(box_.Text());
    if (q == lastQuery_) return;
    lastQuery_ = q;
    if (q.empty()) {
      content_->Clear();
      hint_.Text(T(L"Найдите любимую музыку"));
      hint_.Visibility(Visibility::Visible);
      return;
    }
    const uint32_t generation = ++generation_;
    std::weak_ptr<SearchPage> weak = shared_from_this();
    Core::Get().View(L"search", q, [weak, generation](JsonObject const& view) {
      auto self = weak.lock();
      // Only the answer to the latest query counts.
      if (!self || generation != self->generation_) return;
      self->Render(view);
    });
  }

  void Render(JsonObject const& view) {
    content_->Clear();
    if (view.HasKey(L"error")) {
      hint_.Text(T(L"Поиск не удался. Проверьте соединение."));
      hint_.Visibility(Visibility::Visible);
      return;
    }
    auto items = Arr(view, L"items");
    if (!items || items.Size() == 0) {
      hint_.Text(T(L"Ничего не найдено"));
      hint_.Visibility(Visibility::Visible);
      return;
    }
    hint_.Visibility(Visibility::Collapsed);
    // No context: a tapped track plays with the other tracks found.
    content_->SetContext(L"");
    for (auto const& v : items) content_->Append(v.GetObject(), true);
    list_.ChangeView(nullptr, 0.0, nullptr);
  }

  Grid root_{nullptr};
  TextBox box_{nullptr};
  ScrollViewer list_{nullptr};
  std::shared_ptr<ContentList> content_;
  TextBlock hint_{nullptr};
  DispatcherTimer debounce_{nullptr};
  std::wstring lastQuery_;
  uint32_t generation_ = 0;
};

}  // namespace

std::shared_ptr<Page> MakeSearchPage() {
  auto page = std::make_shared<SearchPage>();
  page->Wire();
  return page;
}

}  // namespace spotify
