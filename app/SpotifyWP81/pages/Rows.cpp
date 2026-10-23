#include "pch.h"
#include "Rows.h"

#include "../Core.h"
#include "../Log.h"
#include "../Shell.h"
#include "../Theme.h"

using namespace winrt;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Controls::Primitives;

namespace spotify {

namespace t = theme;
using namespace json;

FrameworkElement MakeRow(JsonObject const& item, bool showCover) {
  auto kind = Str(item, L"kind");
  if (kind == L"header") {
    auto h = t::Label(Str(item, L"title"), 20, true);
    h.Margin(ThicknessHelper::FromLengths(16, 20, 16, 8));
    return h;
  }

  // A Grid has no padding on Windows Phone 8.1: the outer one is the row
  // that takes the taps and lights up, the inner one keeps its distance from
  // the edges by its margin.
  Grid outer;
  outer.Background(t::Brush(ColorHelper::FromArgb(0, 0, 0, 0)));
  Grid row;
  row.Margin(ThicknessHelper::FromLengths(16, 6, 12, 6));
  outer.Children().Append(row);
  ColumnDefinition c0, c1, c2;
  c0.Width(GridLengthHelper::Auto());
  c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
  c2.Width(GridLengthHelper::Auto());
  row.ColumnDefinitions().Append(c0);
  row.ColumnDefinitions().Append(c1);
  row.ColumnDefinitions().Append(c2);

  const bool round = kind == L"artist";
  if (showCover || kind != L"track") {
    auto cover = t::Cover(Str(item, L"image"), 48, round);
    cover.Margin(ThicknessHelper::FromLengths(0, 0, 12, 0));
    Grid::SetColumn(cover, 0);
    row.Children().Append(cover);
  }

  StackPanel text;
  text.VerticalAlignment(VerticalAlignment::Center);
  auto title = t::Label(Str(item, L"title"), 15);
  bool playable = Bool(item, L"playable", true);
  if (!playable) title.Foreground(t::TextDimBrush());
  text.Children().Append(title);
  StackPanel sub;
  sub.Orientation(Orientation::Horizontal);
  if (Bool(item, L"explicit")) {
    Border badge;
    badge.Background(t::TextDimBrush());
    badge.CornerRadius(CornerRadiusHelper::FromUniformRadius(2));
    badge.Padding(ThicknessHelper::FromLengths(4, 0, 4, 0));
    badge.Margin(ThicknessHelper::FromLengths(0, 2, 6, 0));
    badge.VerticalAlignment(VerticalAlignment::Center);
    auto e = t::Label(L"E", 10, true);
    e.Foreground(t::BackgroundBrush());
    badge.Child(e);
    sub.Children().Append(badge);
  }
  sub.Children().Append(t::Label(Str(item, L"subtitle"), 13, false, true));
  text.Children().Append(sub);
  Grid::SetColumn(text, 1);
  row.Children().Append(text);

  double duration = Num(item, L"duration_ms");
  if ((kind == L"track" || kind == L"episode") && duration > 0) {
    auto d = t::Label(t::FormatTime(duration), 12, false, true);
    d.VerticalAlignment(VerticalAlignment::Center);
    d.Margin(ThicknessHelper::FromLengths(8, 0, 0, 0));
    Grid::SetColumn(d, 2);
    row.Children().Append(d);
  } else if (kind != L"track" && kind != L"episode") {
    auto chevron = t::Glyph(L"\uE097", 12, true);  // Segoe UI Symbol: a thin chevron
    chevron.Margin(ThicknessHelper::FromLengths(8, 0, 0, 0));
    Grid::SetColumn(chevron, 2);
    row.Children().Append(chevron);
  }
  return outer;
}

void ActivateRow(RowSet const& rows, size_t index) {
  if (index >= rows.items.size()) return;
  auto const& item = rows.items[index];
  auto kind = Str(item, L"kind");
  auto uri = Str(item, L"uri");
  if (kind == L"header" || uri.empty()) return;

  if (kind == L"track" || kind == L"episode") {
    if (!Bool(item, L"playable", true)) {
      Shell::Get().Toast(T(L"Этот трек недоступен в вашей стране"));
      return;
    }
    JsonObject req;
    req.Insert(L"uri", S(uri));
    if (!rows.context.empty()) {
      req.Insert(L"context", S(rows.context));
      req.Insert(L"index", N(Num(item, L"index")));
    } else {
      // No context (search results): play the tracks of this screen, from
      // the tapped one on.
      JsonArray uris;
      double position = 0;
      for (auto const& other : rows.items) {
        auto k = Str(other, L"kind");
        if (k != L"track" && k != L"episode") continue;
        if (&other == &item) position = uris.Size();
        uris.Append(S(Str(other, L"uri")));
      }
      req.Insert(L"uris", uris);
      req.Insert(L"index", N(position));
    }
    // A refusal comes back as "not_connected" (Shell::OnCoreEvent).
    Core::Get().Play(req);
    return;
  }
  if (Bool(item, L"dj")) {
    // The DJ opens only when Spotify gives this account a personal one; the
    // core knows once it has asked (usually already, from loading home).
    auto title = Str(item, L"title");
    Core::Get().View(L"dj_check", uri, [uri, title](JsonObject const& r) {
      if (Bool(r, L"available")) {
        Shell::Get().Open(L"playlist", uri, title);
      } else {
        Shell::Get().Toast(T(L"DJ недоступен: Spotify не включил его для вашего аккаунта. "
                           L"Официальные приложения в этом случае тоже его не открывают."),
                           7000);
      }
    });
    return;
  }
  Shell::Get().Open(kind, uri, Str(item, L"title"));
}

void ShowRowMenu(FrameworkElement const& anchor, JsonObject const& item) {
  auto kind = Str(item, L"kind");
  auto uri = Str(item, L"uri");
  MenuFlyout menu;
  auto add = [&](std::wstring const& text, std::function<void()> action) {
    MenuFlyoutItem entry;
    entry.Text(text);
    entry.Click([action = std::move(action)](auto const&, auto const&) { action(); });
    menu.Items().Append(entry);
  };
  // One reply for every library change: say what happened.
  auto write = [uri](wchar_t const* set, bool remove, std::wstring done) {
    Core::Get().LibraryWrite(set, uri, remove, [done](JsonObject const& r) {
      Shell::Get().Toast(r.HasKey(L"error") ? T(L"Не удалось изменить медиатеку") : done);
    });
  };
  if (kind == L"track" || kind == L"episode") {
    add(T(L"Добавить в очередь"), [uri] {
      Core::Get().AddToQueue(uri);
      Shell::Get().Toast(T(L"Добавлено в очередь"));
    });
  }
  if (kind == L"track") {
    add(T(L"Сохранить в «Любимые треки»"),
        [write] { write(L"collection", false, T(L"Сохранено в «Любимые треки»")); });
    add(T(L"Убрать из «Любимых треков»"),
        [write] { write(L"collection", true, T(L"Убрано из «Любимых треков»")); });
  } else if (kind == L"album") {
    add(T(L"Сохранить альбом"), [write] { write(L"collection", false, T(L"Альбом сохранён")); });
    add(T(L"Убрать альбом из медиатеки"),
        [write] { write(L"collection", true, T(L"Альбом убран из медиатеки")); });
  } else if (kind == L"artist") {
    add(T(L"Подписаться"), [write] { write(L"artist", false, T(L"Вы подписались")); });
    add(T(L"Отписаться"), [write] { write(L"artist", true, T(L"Вы отписались")); });
  }
  if (menu.Items().Size() > 0) menu.ShowAt(anchor);
}

}  // namespace spotify
