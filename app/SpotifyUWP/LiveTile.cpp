// LiveTile.cpp -- the Start tile as a now-playing card.
//
// One adaptive tile notification (Windows 10's tile schema, which 1703
// phones render) with a binding for every size: the small tile is the cover
// alone, the medium one the cover behind the title and artist, the wide and
// large ones the cover beside them. The last track stays on the tile after
// the app is closed, as with the system's own music app; signing out puts
// the drawn tile back.
#include "pch.h"
#include "LiveTile.h"

#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.h>

#include "Log.h"

using namespace winrt;
using namespace winrt::Windows::Data::Xml::Dom;
using namespace winrt::Windows::UI::Notifications;

namespace spotify::tile {
namespace {

std::wstring Escape(std::wstring const& text) {
  std::wstring out;
  out.reserve(text.size());
  for (wchar_t c : text) {
    switch (c) {
      case L'&': out += L"&amp;"; break;
      case L'<': out += L"&lt;"; break;
      case L'>': out += L"&gt;"; break;
      case L'"': out += L"&quot;"; break;
      case L'\'': out += L"&apos;"; break;
      default: out += c; break;
    }
  }
  return out;
}

std::wstring TileXml(std::wstring const& title, std::wstring const& artist,
                     std::wstring const& album, std::wstring const& cover) {
  const std::wstring t = Escape(title);
  const std::wstring a = Escape(artist);
  const std::wstring al = Escape(album);
  const std::wstring image =
      cover.empty() ? L"" : L"<image src=\"" + Escape(cover) + L"\" placement=\"background\" hint-overlay=\"40\"/>";
  const std::wstring side =
      cover.empty() ? L"" : L"<subgroup hint-weight=\"40\"><image src=\"" + Escape(cover) + L"\"/></subgroup>";
  std::wstring xml = L"<tile><visual branding=\"name\" displayName=\"SpotiUWP\">";
  // Small: the cover and nothing else.
  xml += L"<binding template=\"TileSmall\" branding=\"none\">";
  xml += cover.empty() ? L"<text hint-style=\"caption\">" + t + L"</text>"
                       : L"<image src=\"" + Escape(cover) + L"\" placement=\"background\"/>";
  xml += L"</binding>";
  // Medium: the cover behind, the title and artist at the bottom.
  xml += L"<binding template=\"TileMedium\" hint-textStacking=\"bottom\">" + image +
         L"<text hint-style=\"caption\" hint-wrap=\"true\" hint-maxLines=\"2\">" + t + L"</text>" +
         L"<text hint-style=\"captionSubtle\">" + a + L"</text></binding>";
  // Wide and large: the cover beside the words.
  const std::wstring words = L"<subgroup hint-textStacking=\"center\">"
                             L"<text hint-style=\"base\" hint-wrap=\"true\" hint-maxLines=\"2\">" + t + L"</text>"
                             L"<text hint-style=\"captionSubtle\">" + a + L"</text>"
                             L"<text hint-style=\"captionSubtle\">" + al + L"</text></subgroup>";
  xml += L"<binding template=\"TileWide\"><group>" + side + words + L"</group></binding>";
  xml += L"<binding template=\"TileLarge\" hint-textStacking=\"bottom\">" + image +
         L"<text hint-style=\"subtitle\" hint-wrap=\"true\" hint-maxLines=\"2\">" + t + L"</text>" +
         L"<text hint-style=\"bodySubtle\">" + a + L"</text>" +
         L"<text hint-style=\"captionSubtle\">" + al + L"</text></binding>";
  xml += L"</visual></tile>";
  return xml;
}

std::wstring gShown;

}  // namespace

void ShowTrack(std::wstring const& title, std::wstring const& artist,
               std::wstring const& album, std::wstring const& cover) {
  if (title.empty()) return;
  const std::wstring key = title + L"\n" + artist + L"\n" + cover;
  if (key == gShown) return;  // the same track again (a reconnect, a seek)
  try {
    XmlDocument doc;
    doc.LoadXml(TileXml(title, artist, album, cover));
    auto updater = TileUpdateManager::CreateTileUpdaterForApplication();
    updater.EnableNotificationQueue(false);
    updater.Update(TileNotification(doc));
    gShown = key;
  } catch (hresult_error const& e) {
    Log::Write(L"tile: could not show the track", std::wstring(e.message()));
  }
}

void Clear() {
  gShown.clear();
  try {
    TileUpdateManager::CreateTileUpdaterForApplication().Clear();
  } catch (hresult_error const&) {
  }
}

}  // namespace spotify::tile
