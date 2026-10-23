// Pages.h -- the screens. Each is built in code; see pages/.
#pragma once

#include <memory>
#include <string>

#include "Shell.h"

namespace spotify {

std::shared_ptr<Page> MakeLoginPage(std::wstring const& message);
// Any screen the core can build (core/src/views.rs): home, playlists,
// liked, albums, artists, shows, recent, playlist, album, artist, show.
std::shared_ptr<Page> MakeListPage(std::wstring const& kind,
                                   std::wstring const& arg,
                                   std::wstring const& title);
std::shared_ptr<Page> MakeSearchPage();
std::shared_ptr<Page> MakeLibraryPage();
std::shared_ptr<Page> MakeSettingsPage();
std::shared_ptr<Page> MakeNowPlayingPage();
std::shared_ptr<Page> MakeLyricsPage();

}  // namespace spotify
