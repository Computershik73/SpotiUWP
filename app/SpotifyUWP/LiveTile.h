// LiveTile.h -- the Start tile shows what is playing: the cover, the title
// and the artist, as Groove's does.
#pragma once

#include <string>

namespace spotify::tile {

// The track now playing. The cover is a web address (i.scdn.co, up to
// 300 px): the tile fetches it itself.
void ShowTrack(std::wstring const& title, std::wstring const& artist,
               std::wstring const& album, std::wstring const& cover);

// Back to the plain tile (signed out).
void Clear();

}  // namespace spotify::tile
