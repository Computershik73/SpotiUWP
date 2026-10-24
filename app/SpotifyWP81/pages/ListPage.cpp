// ListPage.cpp -- every screen the core builds: home, a playlist, an album,
// an artist, a home section, the library's collections. What goes in it is
// decided by the core (core/src/views.rs); this only draws it -- rows for
// tracks, grids of tiles for everything else (pages/Content, pages/Tiles).
#include "pch.h"

#include <winrt/Windows.UI.Xaml.Interop.h>

#include "../Core.h"
#include "../Log.h"
#include "../Pages.h"
#include "../Theme.h"
#include "Content.h"
#include "Rows.h"

using namespace winrt;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Input;

namespace spotify {

namespace t = theme;
using namespace json;

Style StretchItemStyle() {
  static Style style{nullptr};
  if (!style) {
    style = Style(xaml_typename<ListViewItem>());
    style.Setters().Append(Setter(Control::HorizontalContentAlignmentProperty(),
                                  box_value(HorizontalAlignment::Stretch)));
    style.Setters().Append(Setter(Control::PaddingProperty(),
                                  box_value(ThicknessHelper::FromUniformLength(0))));
    style.Setters().Append(Setter(FrameworkElement::MinHeightProperty(), box_value(0.0)));
  }
  return style;
}

Grid PageHeader(std::wstring const& title, bool withBack) {
  Grid bar;
  bar.Height(52);
  ColumnDefinition c0, c1;
  c0.Width(GridLengthHelper::Auto());
  c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
  bar.ColumnDefinitions().Append(c0);
  bar.ColumnDefinitions().Append(c1);
  if (withBack) {
    auto back = t::IconButton(t::glyph::Back, 18, [] { Shell::Get().Back(); });
    Grid::SetColumn(back, 0);
    bar.Children().Append(back);
  }
  auto label = t::Label(title, withBack ? 18 : 26, true);
  label.VerticalAlignment(VerticalAlignment::Center);
  label.Margin(ThicknessHelper::FromLengths(withBack ? 4 : 16, 0, 16, 0));
  Grid::SetColumn(label, 1);
  bar.Children().Append(label);
  return bar;
}

namespace {

void PlayContext(std::wstring const& context, bool shuffle) {
  JsonObject req;
  req.Insert(L"context", S(context));
  if (shuffle) {
    req.Insert(L"shuffle", B(true));
  } else {
    req.Insert(L"index", N(0));
  }
  // A refusal comes back as "not_connected" (Shell::OnCoreEvent).
  Core::Get().Play(req);
}

class ListPage : public Page, public std::enable_shared_from_this<ListPage> {
 public:
  ListPage(std::wstring kind, std::wstring arg, std::wstring title)
      : kind_(std::move(kind)), arg_(std::move(arg)), title_(std::move(title)) {
    root_ = Grid();
    root_.Background(t::BackgroundBrush());
    RowDefinition r0, r1;
    r0.Height(GridLengthHelper::Auto());
    r1.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    root_.RowDefinitions().Append(r0);
    root_.RowDefinitions().Append(r1);

    bar_ = PageHeader(title_.empty() ? L" " : title_, kind_ != L"home");
    root_.Children().Append(bar_);

    scroll_ = ScrollViewer();
    scroll_.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
    body_ = StackPanel();
    body_.Margin(ThicknessHelper::FromLengths(0, 0, 0, 24));
    scroll_.Content(body_);
    Grid::SetRow(scroll_, 1);
    root_.Children().Append(scroll_);

    status_ = StackPanel();
    status_.VerticalAlignment(VerticalAlignment::Center);
    status_.HorizontalAlignment(HorizontalAlignment::Center);
    ring_ = ProgressRing();
    ring_.Foreground(t::AccentBrush());
    ring_.Width(40);
    ring_.Height(40);
    status_.Children().Append(ring_);
    message_ = t::Label(L"", 14, false, true);
    message_.TextWrapping(TextWrapping::Wrap);
    message_.TextAlignment(TextAlignment::Center);
    message_.Margin(ThicknessHelper::FromLengths(24, 12, 24, 12));
    status_.Children().Append(message_);
    retry_ = t::PillButton(T(L"Повторить"), [this] {
      autoRetries_ = 0;
      Load();
    }, false);
    retry_.HorizontalAlignment(HorizontalAlignment::Center);
    retry_.Visibility(Visibility::Collapsed);
    status_.Children().Append(retry_);
    Grid::SetRow(status_, 1);
    root_.Children().Append(status_);
  }

  ~ListPage() override { Core::Get().Unsubscribe(token_); }

  void Wire() {
    std::weak_ptr<ListPage> weak = shared_from_this();
    // A screen asked for before the session was up loads once it is.
    token_ = Core::Get().Subscribe([weak](std::wstring const& kind, JsonObject const& p) {
      auto self = weak.lock();
      if (!self || kind != L"session" || Str(p, L"state") != L"connected") return;
      self->OnConnected();
    });
    // The next page is fetched before the end of this one is reached.
    scroll_.ViewChanged([weak](auto const&, auto const&) {
      auto self = weak.lock();
      if (!self || self->next_.empty()) return;
      if (self->scroll_.VerticalOffset() + self->scroll_.ViewportHeight() >
          self->scroll_.ExtentHeight() - 600) {
        self->LoadMore();
      }
    });
  }

  UIElement Root() override { return root_; }

  void OnShown() override {
    if (!loaded_ && !loading_) Load();
  }

 private:
  // The core answers a screen asked for while it connects with "no_token",
  // and that answer can arrive after the "connected" event itself (the
  // request and the connection run on different threads of the core). A
  // request still in flight when the session comes up is therefore made
  // again when its answer is a refusal (Render); one that already failed is
  // made again now. (A wait for an automatic retry counts as in flight.)
  void OnConnected() {
    if (loaded_) return;
    autoRetries_ = 0;
    if (loading_) {
      connectedWhileLoading_ = true;
    } else {
      Load();
    }
  }

  void Load() {
    loading_ = true;
    ring_.IsActive(true);
    ring_.Visibility(Visibility::Visible);
    message_.Text(L"");
    retry_.Visibility(Visibility::Collapsed);
    status_.Visibility(Visibility::Visible);
    std::weak_ptr<ListPage> weak = shared_from_this();
    Core::Get().View(kind_, arg_, [weak](JsonObject const& view) {
      if (auto self = weak.lock()) self->Render(view);
    });
  }

  void ShowError(JsonObject const& view) {
    ring_.IsActive(false);
    ring_.Visibility(Visibility::Collapsed);
    auto error = Str(view, L"error");
    std::wstring text;
    if (error == L"unavailable") {
      text = T(L"DJ недоступен: Spotify не включил его для вашего аккаунта.");
      retry_.Visibility(Visibility::Collapsed);
      message_.Text(text);
      return;
    } else if (error == L"no_token") {
      text = T(L"Ожидание подключения к Spotify…");
    } else if (error == L"network") {
      text = T(L"Нет соединения со Spotify.");
    } else {
      int status = static_cast<int>(Num(view, L"status"));
      text = status == 429 ? T(L"Spotify просит подождать (слишком много запросов).")
             : status == 404 ? T(L"Не найдено.")
                             : T(L"Ошибка Spotify (") + std::to_wstring(status) + L").";
    }
    message_.Text(text);
    retry_.Visibility(Visibility::Visible);
  }

  // Whether an error is worth asking again for by itself: the session or its
  // tokens not ready yet (just after connecting), the network, the server.
  static bool Transient(JsonObject const& view) {
    const auto error = Str(view, L"error");
    const int status = static_cast<int>(Num(view, L"status"));
    return error == L"no_token" || error == L"network" || status == 401 || status >= 500;
  }

  void Render(JsonObject const& view) {
    loading_ = false;
    const bool connectedMeanwhile = connectedWhileLoading_;
    connectedWhileLoading_ = false;
    if (view.HasKey(L"error")) {
      // Not loaded yet, with a session up (or one that came up while this was
      // asked for): again in a moment, a few times, before the error shows.
      // Right after signing in, the first answers can be refusals: the
      // session's tokens are still being fetched.
      if (Transient(view) && (connectedMeanwhile || Shell::Get().SignedIn()) && autoRetries_ < 4) {
        const int delayMs = 700 << autoRetries_;
        ++autoRetries_;
        Log::Write(L"list: " + kind_ + L" failed (" + Str(view, L"error") + L"), asking again in " +
                   std::to_wstring(delayMs) + L" ms");
        loading_ = true;
        if (!retryTimer_) {
          retryTimer_ = DispatcherTimer();
          std::weak_ptr<ListPage> weak = shared_from_this();
          retryTimer_.Tick([weak](auto const&, auto const&) {
            auto self = weak.lock();
            if (!self) return;
            self->retryTimer_.Stop();
            self->Load();
          });
        }
        retryTimer_.Interval(std::chrono::milliseconds(delayMs));
        retryTimer_.Start();
        return;
      }
      ShowError(view);
      return;
    }
    autoRetries_ = 0;
    loaded_ = true;
    status_.Visibility(Visibility::Collapsed);
    ring_.IsActive(false);

    auto title = Str(view, L"title", title_);
    if (title_.empty() || kind_ == L"home") {
      root_.Children().RemoveAt(0);
      bar_ = PageHeader(title, kind_ != L"home");
      root_.Children().InsertAt(0, bar_);
    }
    body_.Children().Clear();
    body_.Children().Append(MakeHeaderBlock(view));

    content_ = ContentList::Create();
    content_->SetContext(Str(view, L"context"));
    content_->SetGridLayout(Str(view, L"layout") == L"grid");
    body_.Children().Append(content_->Root());
    if (auto items = Arr(view, L"items")) {
      for (auto const& v : items) content_->Append(v.GetObject(), kind_ != L"album");
    }
    next_ = Str(view, L"next");
    moreKind_ = Str(view, L"more_kind");

    more_ = t::Label(L"", 14, false, true);
    more_.HorizontalAlignment(HorizontalAlignment::Center);
    more_.Margin(ThicknessHelper::FromLengths(16, 16, 16, 8));
    body_.Children().Append(more_);
  }

  void LoadMore() {
    if (next_.empty() || loadingMore_) return;
    loadingMore_ = true;
    more_.Text(T(L"Загрузка…"));
    std::weak_ptr<ListPage> weak = shared_from_this();
    Core::Get().View(L"more",
                     moreKind_ + L" " + next_ + L" " + std::to_wstring(content_->Count()),
                     [weak](JsonObject const& page) {
                       auto self = weak.lock();
                       if (!self) return;
                       self->loadingMore_ = false;
                       self->more_.Text(L"");
                       if (page.HasKey(L"error")) {
                         Shell::Get().Toast(T(L"Не удалось загрузить продолжение"));
                         self->next_.clear();
                         return;
                       }
                       if (auto items = Arr(page, L"items")) {
                         for (auto const& v : items) {
                           self->content_->Append(v.GetObject(), self->kind_ != L"album");
                         }
                       }
                       self->next_ = Str(page, L"next");
                     });
  }

  UIElement MakeHeaderBlock(JsonObject const& view) {
    StackPanel h;
    auto image = Str(view, L"image");
    const bool collection = kind_ == L"playlist" || kind_ == L"album" ||
                            kind_ == L"artist" || kind_ == L"show" ||
                            kind_ == L"liked" || kind_ == L"offline";
    // The feed's own filters: all, music, podcasts.
    if (auto chips = Arr(view, L"chips")) {
      StackPanel row;
      row.Orientation(Orientation::Horizontal);
      row.Margin(ThicknessHelper::FromLengths(16, 0, 16, 8));
      auto current = Str(view, L"facet");
      std::weak_ptr<ListPage> weak = shared_from_this();
      for (auto const& v : chips) {
        auto chip = v.GetObject();
        auto id = Str(chip, L"id");
        const bool on = id == current;
        Button b;
        auto label = t::Label(Str(chip, L"label"), 13, true);
        label.Foreground(on ? t::BackgroundBrush() : t::TextBrush());
        b.Content(label);
        b.Background(on ? t::AccentBrush() : t::ElevatedBrush());
        b.BorderThickness(ThicknessHelper::FromUniformLength(0));
        b.Padding(ThicknessHelper::FromLengths(14, 6, 14, 6));
        b.Margin(ThicknessHelper::FromLengths(0, 0, 8, 0));
        b.MinWidth(0);
        b.MinHeight(0);
        b.Click([weak, id](auto const&, auto const&) {
          auto self = weak.lock();
          if (!self || self->arg_ == id) return;
          self->arg_ = id;
          self->Load();
        });
        row.Children().Append(b);
      }
      h.Children().Append(row);
    }
    if (!collection) {
      auto sub = Str(view, L"subtitle");
      if (!sub.empty()) {
        auto s = t::Label(sub, 13, false, true);
        s.Margin(ThicknessHelper::FromLengths(16, 0, 16, 8));
        h.Children().Append(s);
      }
      return h;
    }
    const bool dj = Bool(view, L"dj");
    h.Margin(ThicknessHelper::FromLengths(16, 8, 16, 8));
    if (!image.empty()) {
      FrameworkElement cover = t::Cover(image, 200, kind_ == L"artist");
      cover.HorizontalAlignment(HorizontalAlignment::Center);
      cover.Margin(ThicknessHelper::FromLengths(0, 0, 0, 16));
      h.Children().Append(cover);
    }
    auto title = t::Label(Str(view, L"title"), 24, true);
    title.TextWrapping(TextWrapping::Wrap);
    title.TextTrimming(TextTrimming::None);
    h.Children().Append(title);
    auto sub = t::Label(Str(view, L"subtitle"), 13, false, true);
    sub.TextWrapping(TextWrapping::Wrap);
    sub.Margin(ThicknessHelper::FromLengths(0, 4, 0, 0));
    h.Children().Append(sub);
    auto desc = Str(view, L"description");
    if (!desc.empty()) {
      auto d = t::Label(dj ? L"«" + desc + L"»" : desc, 12, false, true);
      d.TextWrapping(TextWrapping::Wrap);
      d.MaxLines(dj ? 6 : 3);
      d.Margin(ThicknessHelper::FromLengths(0, 6, 0, 0));
      h.Children().Append(d);
    }
    if (Bool(view, L"dj_generic")) {
      auto warn = t::Label(T(L"Spotify не включил DJ для этого аккаунта (официальные приложения "
                           L"его в таком случае не открывают), и сервер отдаёт одну и ту же "
                           L"общую подборку. Персональной она станет, когда DJ появится в "
                           L"вашем аккаунте."),
                           12, false, true);
      warn.TextWrapping(TextWrapping::Wrap);
      warn.Foreground(t::AccentBrush());
      warn.Margin(ThicknessHelper::FromLengths(0, 8, 0, 0));
      h.Children().Append(warn);
    }
    auto context = Str(view, L"context");
    if (!context.empty()) {
      if (dj) {
        // The DJ is not shuffled; it has one button, as in the apps.
        auto play = t::PillButton(T(L"Включить DJ"), [context] { PlayContext(context, false); });
        play.Margin(ThicknessHelper::FromLengths(0, 16, 0, 0));
        h.Children().Append(play);
        return h;
      }
      Grid buttons;
      buttons.Margin(ThicknessHelper::FromLengths(0, 16, 0, 0));
      ColumnDefinition a, b;
      a.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
      b.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
      buttons.ColumnDefinitions().Append(a);
      buttons.ColumnDefinitions().Append(b);
      auto play = t::PillButton(T(L"Слушать"), [context] { PlayContext(context, false); });
      play.Margin(ThicknessHelper::FromLengths(0, 0, 6, 0));
      auto shuffle = t::PillButton(T(L"Перемешать"), [context] { PlayContext(context, true); }, false);
      shuffle.Margin(ThicknessHelper::FromLengths(6, 0, 0, 0));
      Grid::SetColumn(shuffle, 1);
      buttons.Children().Append(play);
      buttons.Children().Append(shuffle);
      h.Children().Append(buttons);
    }
    return h;
  }

  std::wstring kind_, arg_, title_;
  Grid root_{nullptr};
  Grid bar_{nullptr};
  ScrollViewer scroll_{nullptr};
  StackPanel body_{nullptr};
  StackPanel status_{nullptr};
  ProgressRing ring_{nullptr};
  TextBlock message_{nullptr};
  TextBlock more_{nullptr};
  Button retry_{nullptr};
  std::shared_ptr<ContentList> content_;
  std::wstring next_, moreKind_;
  bool loaded_ = false;
  bool loading_ = false;
  bool loadingMore_ = false;
  bool connectedWhileLoading_ = false;
  int autoRetries_ = 0;
  DispatcherTimer retryTimer_{nullptr};
  int token_ = 0;
};

}  // namespace

std::shared_ptr<Page> MakeListPage(std::wstring const& kind, std::wstring const& arg,
                                   std::wstring const& title) {
  auto page = std::make_shared<ListPage>(kind, arg, title);
  page->Wire();
  return page;
}

}  // namespace spotify
