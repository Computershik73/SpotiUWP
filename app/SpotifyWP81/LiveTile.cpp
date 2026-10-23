// LiveTile.cpp -- the Start tile as a now-playing card.
//
// One tile notification with a binding for every size, in the Windows 8.1
// tile schema (version 2; the adaptive templates are Windows 10's): the small
// tile is the cover, the medium one the cover that turns to show the title
// and artist, the wide one the cover beside them. Sent from the audio task,
// so the tile follows the music with the app closed too. The last track stays
// on the tile after the app is closed, as with the system's own music app;
// signing out puts the drawn tile back.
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
  const std::wstring c = Escape(cover);
  std::wstring xml = L"<tile><visual version=\"2\" branding=\"name\">";
  if (cover.empty()) {
    // No picture: the words alone.
    xml += L"<binding template=\"TileSquare150x150Text02\" fallback=\"TileSquareText02\">"
           L"<text id=\"1\">" + t + L"</text><text id=\"2\">" + a + L"</text></binding>";
    xml += L"<binding template=\"TileWide310x150Text01\" fallback=\"TileWideText01\">"
           L"<text id=\"1\">" + t + L"</text><text id=\"2\">" + a + L"</text>"
           L"<text id=\"3\">" + al + L"</text></binding>";
  } else {
    // Small: the cover and nothing else.
    xml += L"<binding template=\"TileSquare71x71Image\" branding=\"none\">"
           L"<image id=\"1\" src=\"" + c + L"\"/></binding>";
    // Medium: the cover, turning to the title and artist.
    xml += L"<binding template=\"TileSquare150x150PeekImageAndText02\" fallback=\"TileSquarePeekImageAndText02\">"
           L"<image id=\"1\" src=\"" + c + L"\"/>"
           L"<text id=\"1\">" + t + L"</text><text id=\"2\">" + a + L"</text></binding>";
    // Wide: the cover beside the words.
    xml += L"<binding template=\"TileWide310x150SmallImageAndText02\" fallback=\"TileWideSmallImageAndText02\">"
           L"<image id=\"1\" src=\"" + c + L"\"/>"
           L"<text id=\"1\">" + t + L"</text><text id=\"2\">" + a + L"</text>"
           L"<text id=\"3\">" + al + L"</text></binding>";
  }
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
