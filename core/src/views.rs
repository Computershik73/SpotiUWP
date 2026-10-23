//! The screens of the UI, built from Spotify's internal "spclient" API --
//! the one the official clients use -- through librespot's session.
//!
//! Not from the public Web API: every librespot-based client shares
//! librespot's client ID, and api.spotify.com answers it with "429 API rate
//! limit exceeded" (measured 2026-09-25, with the OAuth token and with
//! Login5's alike; keymaster, which could mint tokens for other client IDs,
//! answers 403). spclient's limits are per user.
//!
//! Sources:
//!   rootlist                    /playlist/v2/user/<user>/rootlist
//!   a playlist                  /playlist/v2/playlist/<id>
//!   saved albums/artists/shows  /collection/v2/paging (see pb.rs)
//!   liked songs, search         /context-resolve/v1/<uri>
//!   recently played             /recently-played/v3/user/<user>/...
//!   names, covers, durations    /extended-metadata/v0 (batched)
//!
//! The shell draws every screen the same way, so the shaping happens here.
//! A view is:
//!
//! ```json
//! { "title": "...", "subtitle": "...", "image": "https://...",
//!   "context": "spotify:playlist:...",        // what a tap on a track plays
//!   "items": [ { "kind": "track", "uri": "...", "title": "...",
//!                "subtitle": "...", "image": "...", "duration_ms": 0,
//!                "index": 0, "explicit": false }, ... ],
//!   "next": "50" | null,                      // offset of the next page
//!   "more_kind": "list:<key>" }
//! ```
//!
//! `kind` is one of track, episode, playlist, album, artist, show, link,
//! header. `index` is the track's position in `context`.

use std::collections::HashMap;
use std::sync::Arc;
use std::time::Duration;

use http::{HeaderMap, HeaderValue, Method, header::ACCEPT, header::CONTENT_TYPE};
use crate::i18n::tr;
use librespot_core::{SpotifyId, session::Session};
use librespot_protocol::extended_metadata::{BatchedEntityRequest, EntityRequest, ExtensionQuery};
use librespot_protocol::extension_kind::ExtensionKind;
use librespot_protocol::metadata::{Album, Artist, Episode, ImageGroup, Show, Track, album};
use librespot_protocol::playlist4_external::{ListAttributes, SelectedListContent};
use log::{info, warn};
use protobuf::{EnumOrUnknown, Message};
use serde_json::{Value, json};

use crate::pb;
use crate::state::Core;
use crate::{dj, graphql};

const API: &str = "https://api.spotify.com/v1";
const PAGE: usize = 50;
const COLLECTION_PROTO: &str = "application/vnd.collection-v2.spotify.proto";

pub enum ApiError {
    NoToken,
    Status(u16, String),
    Network(String),
    /// Something Spotify does not offer this account (the DJ, for one).
    Unavailable(String),
}

impl ApiError {
    pub fn to_json(&self) -> Value {
        match self {
            ApiError::NoToken => json!({"error": "no_token", "message": "not connected"}),
            ApiError::Status(code, body) => {
                json!({"error": "http", "status": code, "message": body})
            }
            ApiError::Network(msg) => json!({"error": "network", "message": msg}),
            ApiError::Unavailable(what) => json!({"error": "unavailable", "message": what}),
        }
    }
}

impl From<librespot_core::Error> for ApiError {
    fn from(e: librespot_core::Error) -> Self {
        use librespot_core::error::ErrorKind::*;
        match e.kind {
            NotFound => ApiError::Status(404, e.to_string()),
            PermissionDenied => ApiError::Status(403, e.to_string()),
            ResourceExhausted => ApiError::Status(429, e.to_string()),
            _ => ApiError::Network(e.to_string()),
        }
    }
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

/// i.scdn.co serves every image by its file id.
fn image_url(group: &[librespot_protocol::metadata::Image], large: bool) -> Value {
    use librespot_protocol::metadata::image::Size;
    // DEFAULT is 300 px, SMALL 64, LARGE 640.
    let want = if large { Size::LARGE } else { Size::DEFAULT };
    let pick = group
        .iter()
        .find(|i| i.size() == want)
        .or_else(|| group.iter().find(|i| i.size() == Size::DEFAULT))
        .or_else(|| group.first());
    match pick.and_then(|i| i.file_id.as_ref()) {
        Some(id) if !id.is_empty() => json!(format!("https://i.scdn.co/image/{}", hex(id))),
        _ => Value::Null,
    }
}

fn group_url(group: &protobuf::MessageField<ImageGroup>, large: bool) -> Value {
    group.as_ref().map(|g| image_url(&g.image, large)).unwrap_or(Value::Null)
}

fn gid_uri(kind: &str, gid: &Option<Vec<u8>>) -> Option<String> {
    let gid = gid.as_ref()?;
    let id = SpotifyId::from_raw(gid).ok()?;
    Some(format!("spotify:{kind}:{}", id.to_base62()))
}

/// A playlist's picture: the attribute's own sizes, or its mosaic id.
fn list_picture(a: &ListAttributes) -> Value {
    if let Some(size) = a
        .picture_size
        .iter()
        .find(|s| s.target_name() == "default")
        .or(a.picture_size.first())
    {
        if !size.url().is_empty() {
            return json!(size.url());
        }
    }
    if !a.picture().is_empty() {
        return json!(format!("https://i.scdn.co/image/{}", hex(a.picture())));
    }
    Value::Null
}

fn track_row(uri: &str, t: &Track, index: usize) -> Value {
    json!({
        "kind": "track",
        "uri": uri,
        "title": t.name(),
        "subtitle": t.artist.iter().map(|a| a.name()).collect::<Vec<_>>().join(", "),
        "album": t.album.name(),
        "image": t.album.as_ref().map(|a| group_url(&a.cover_group, false)).unwrap_or(Value::Null),
        "duration_ms": t.duration(),
        "explicit": t.explicit(),
        "playable": true,
        "index": index,
    })
}

fn episode_row(uri: &str, e: &Episode, index: usize) -> Value {
    let mut image = group_url(&e.cover_image, false);
    if image.is_null() {
        image = e.show.as_ref().map(|s| group_url(&s.cover_image, false)).unwrap_or(Value::Null);
    }
    json!({
        "kind": "episode",
        "uri": uri,
        "title": e.name(),
        "subtitle": e.show.name(),
        "image": image,
        "duration_ms": e.duration(),
        "explicit": e.explicit(),
        "playable": true,
        "index": index,
    })
}

fn album_kind(a: &Album) -> String {
    match a.type_.map(|t| t.enum_value_or_default()) {
        Some(album::Type::SINGLE) => tr("Сингл"),
        Some(album::Type::COMPILATION) => tr("Сборник"),
        Some(album::Type::EP) => "EP".to_owned(),
        _ => tr("Альбом"),
    }
}

fn album_row(uri: &str, a: &Album) -> Value {
    let year = a.date.as_ref().map(|d| d.year()).filter(|y| *y > 0);
    let artists = a.artist.iter().map(|x| x.name()).collect::<Vec<_>>().join(", ");
    let subtitle = match year {
        Some(y) => format!("{} · {artists} · {y}", album_kind(a)),
        None => format!("{} · {artists}", album_kind(a)),
    };
    json!({"kind": "album", "uri": uri, "title": a.name(), "subtitle": subtitle,
           "image": group_url(&a.cover_group, false)})
}

fn artist_image(a: &Artist, large: bool) -> Value {
    let v = group_url(&a.portrait_group, large);
    if v.is_null() { image_url(&a.portrait, large) } else { v }
}

fn artist_row(uri: &str, a: &Artist) -> Value {
    json!({"kind": "artist", "uri": uri, "title": a.name(), "subtitle": tr("Исполнитель"),
           "image": artist_image(a, false)})
}

fn show_row(uri: &str, s: &Show) -> Value {
    json!({"kind": "show", "uri": uri, "title": s.name(), "subtitle": s.publisher(),
           "image": group_url(&s.cover_image, false)})
}

fn liked_link(subtitle: &str) -> Value {
    json!({"kind": "link", "uri": "view:liked", "title": tr("Любимые треки"),
           "subtitle": subtitle, "image": "ms-appx:///Assets/Liked.png"})
}

fn header(title: &str) -> Value {
    json!({"kind": "header", "title": title})
}

fn page_view(
    title: &str,
    subtitle: &str,
    context: &str,
    items: Vec<Value>,
    next: Option<usize>,
    more_kind: &str,
) -> Value {
    json!({
        "title": title,
        "subtitle": subtitle,
        "context": if context.is_empty() { Value::Null } else { json!(context) },
        "items": items,
        "next": next.map(|n| json!(n.to_string())).unwrap_or(Value::Null),
        "more_kind": more_kind,
    })
}

pub(crate) fn tracks_word(n: usize) -> String {
    crate::i18n::plural(n, "{0} трек", "{0} трека", "{0} треков")
}

/// A section of tiles: the shell lays `items` out in a grid sized to the
/// screen, and offers "Показать все" when `uri` names a section it can open.
fn section(title: &str, uri: Option<&str>, items: Vec<Value>) -> Value {
    json!({"kind": "section", "title": title, "uri": uri, "items": items})
}

/// The best image of a GraphQL entity: the first `sources` list found,
/// taking the smallest source that is still at least 300 px across.
fn gql_image(v: &Value) -> Value {
    fn find<'a>(v: &'a Value, depth: usize) -> Option<&'a Vec<Value>> {
        if depth > 6 {
            return None;
        }
        match v {
            Value::Object(map) => {
                if let Some(list) = map.get("sources").and_then(Value::as_array) {
                    if list.iter().any(|s| s["url"].is_string()) {
                        return Some(list);
                    }
                }
                // Covers before anything else an entity might carry.
                for key in ["images", "coverArt", "visuals", "avatarImage", "albumOfTrack", "podcastV2", "data", "items"] {
                    if let Some(found) = map.get(key).and_then(|x| find(x, depth + 1)) {
                        return Some(found);
                    }
                }
                None
            }
            Value::Array(items) => items.iter().find_map(|x| find(x, depth + 1)),
            _ => None,
        }
    }
    let Some(list) = find(v, 0) else { return Value::Null };
    let width = |s: &Value| s["width"].as_u64().unwrap_or(300);
    list.iter()
        .filter(|s| s["url"].is_string() && width(s) >= 300)
        .min_by_key(|s| width(s))
        .or_else(|| list.iter().filter(|s| s["url"].is_string()).max_by_key(|s| width(s)))
        .map(|s| s["url"].clone())
        .unwrap_or(Value::Null)
}

/// One tile out of a GraphQL section item.
fn gql_tile(item: &Value) -> Option<Value> {
    let data = &item["content"]["data"];
    let typename = data["__typename"].as_str()?;
    let uri = data["uri"].as_str().or(item["uri"].as_str())?;
    let names = |list: &Value| {
        list["items"]
            .as_array()
            .map(|a| a.iter().filter_map(|x| x["profile"]["name"].as_str()).collect::<Vec<_>>().join(", "))
            .unwrap_or_default()
    };
    let (kind, title, subtitle) = match typename {
        "Playlist" => ("playlist", data["name"].as_str()?.to_owned(), strip_html(data["description"].as_str().unwrap_or(""))),
        "Album" => ("album", data["name"].as_str()?.to_owned(), names(&data["artists"])),
        "Artist" => ("artist", data["profile"]["name"].as_str()?.to_owned(), tr("Исполнитель")),
        "Podcast" => (
            "show",
            data["name"].as_str()?.to_owned(),
            data["publisher"]["name"].as_str().map(str::to_owned).unwrap_or_else(|| tr("Подкаст")),
        ),
        "Episode" => ("episode", data["name"].as_str()?.to_owned(), data["podcastV2"]["data"]["name"].as_str().unwrap_or("").to_owned()),
        "Track" => ("track", data["name"].as_str()?.to_owned(), names(&data["artists"])),
        _ => return None,
    };
    // A playlist's own attribute image is the one the apps show (mixes, radio).
    let mut image = data["attributes"]
        .as_array()
        .and_then(|a| a.iter().find(|x| x["key"] == "image_url"))
        .map(|x| x["value"].clone())
        .unwrap_or(Value::Null);
    if image.is_null() {
        image = gql_image(data);
    }
    let mut tile = json!({"kind": kind, "uri": uri, "title": title, "subtitle": subtitle, "image": image});
    // For the feed cards of the music and podcast chips: a large picture
    // behind the card, and what the item is, in words.
    let attribute = |key: &str| {
        data["attributes"]
            .as_array()
            .and_then(|a| a.iter().find(|x| x["key"] == key))
            .and_then(|x| x["value"].as_str())
            .map(str::to_owned)
    };
    let background = attribute("header_image_url_desktop")
        .map(Value::from)
        .unwrap_or_else(|| image.clone());
    tile["background"] = background;
    let owner = data["ownerV2"]["data"]["name"].as_str().unwrap_or("");
    let what = match typename {
        "Playlist" if !owner.is_empty() => format!("{} • {owner}", tr("Плейлист")),
        "Playlist" => tr("Плейлист"),
        "Album" => format!("{} • {}", tr("Альбом"), names(&data["artists"])),
        "Artist" => tr("Исполнитель"),
        "Podcast" => format!("{} • {}", tr("Подкаст"), data["publisher"]["name"].as_str().unwrap_or("")),
        "Episode" => format!("{} • {}", tr("Выпуск"), data["podcastV2"]["data"]["name"].as_str().unwrap_or("")),
        _ => String::new(),
    };
    tile["what"] = json!(what);
    let description = match typename {
        "Episode" => strip_html(data["description"].as_str().unwrap_or("")),
        _ => subtitle.clone(),
    };
    tile["description"] = json!(description);
    // The DJ: opened only once its session is known to be personal.
    if data["attributes"]
        .as_array()
        .map(|a| a.iter().any(|x| x["key"] == "lexicon_context_url"))
        .unwrap_or(false)
    {
        tile["dj"] = json!(true);
        // The DJ's own picture is on a CDN not every network reaches; the
        // app's is shown when it cannot be had.
        tile["image_fallback"] = json!("ms-appx:///Assets/DJ.png");
    }
    Some(tile)
}

fn gql_section(s: &Value) -> Option<Value> {
    let items: Vec<Value> = s["sectionItems"]["items"].as_array()?.iter().filter_map(gql_tile).collect();
    if items.is_empty() {
        return None;
    }
    // The untitled top section is the quick-access grid of what was played
    // lately: small tiles, cover beside the name.
    if s["data"]["__typename"] == "HomeShortsSectionData" {
        let mut v = section("", None, items);
        v["layout"] = json!("shortcuts");
        return Some(v);
    }
    // The chips' feed: one big card per "section", each with its own label
    // ("Для тебя", "Тем, кому нравится ..."). Runs of them are joined into
    // one feed by the caller.
    if s["data"]["__typename"] == "HomeFeedBaselineSectionData" {
        let label = s["data"]["title"]["transformedLabel"].as_str().unwrap_or("");
        let cards: Vec<Value> = items
            .into_iter()
            .map(|mut card| {
                card["label"] = json!(label);
                card
            })
            .collect();
        let mut v = section("", None, cards);
        v["layout"] = json!("feed");
        return Some(v);
    }
    let label = s["data"]["title"]["transformedLabel"]
        .as_str()
        .or(s["data"]["title"]["text"].as_str())
        .unwrap_or("");
    let mut v = section(label, s["uri"].as_str(), items);
    // "Только для тебя, {0}": the apps set the fixed part small above the
    // name.
    if let Some(base) = s["data"]["title"]["translatedBaseText"].as_str() {
        if let Some(prefix) = base.strip_suffix("{0}") {
            let prefix = prefix.trim_end();
            if !prefix.is_empty() && label.starts_with(prefix) {
                v["eyebrow"] = json!(prefix);
                v["title"] = json!(label[prefix.len()..].trim());
            }
        }
    }
    if let Some(sub) = s["data"]["subtitle"]["transformedLabel"].as_str().filter(|x| !x.is_empty()) {
        v["subtitle"] = json!(sub);
    }
    Some(v)
}

fn dir_size(dir: &std::path::Path) -> u64 {
    let Ok(entries) = std::fs::read_dir(dir) else { return 0 };
    entries
        .flatten()
        .map(|e| match e.metadata() {
            Ok(m) if m.is_dir() => dir_size(&e.path()),
            Ok(m) => m.len(),
            Err(_) => 0,
        })
        .sum()
}

/// Deletes what is in `dir`, keeping the folder; returns the bytes freed.
/// A file in use (the track playing) stays.
fn clear_dir(dir: &std::path::Path) -> u64 {
    let Ok(entries) = std::fs::read_dir(dir) else { return 0 };
    let mut freed = 0;
    for e in entries.flatten() {
        let path = e.path();
        match e.metadata() {
            Ok(m) if m.is_dir() => {
                freed += clear_dir(&path);
                let _ = std::fs::remove_dir(&path);
            }
            Ok(m) => {
                if std::fs::remove_file(&path).is_ok() {
                    freed += m.len();
                }
            }
            Err(_) => {}
        }
    }
    freed
}

/// The DJ's picture comes with "private, max-age=0": the system would fetch
/// it again on every screen that shows it, so the app keeps it instead. (The
/// genre mixes' covers say the same, and are left to the system on purpose.)
pub(crate) fn uncacheable_host(url: &str) -> bool {
    url.starts_with("https://lexicon-assets.spotifycdn.com/")
}

/// A stable name for a URL: FNV-1a, 64 bits.
fn fnv1a(bytes: &[u8]) -> u64 {
    bytes.iter().fold(0xcbf29ce484222325u64, |h, b| (h ^ *b as u64).wrapping_mul(0x100000001b3))
}

/// Only pictures the shell failed to load land here, so the folder stays
/// small; if it grows anyway, it is emptied.
fn prune_images(dir: &std::path::Path) {
    let Ok(entries) = std::fs::read_dir(dir) else { return };
    let files: Vec<_> = entries.flatten().collect();
    if files.len() > 400 {
        for f in files {
            let _ = std::fs::remove_file(f.path());
        }
    }
}

/// Consecutive feed sections become one feed of cards.
fn join_feed(sections: Vec<Value>) -> Vec<Value> {
    let mut out: Vec<Value> = Vec::with_capacity(sections.len());
    for s in sections {
        let is_feed = s["layout"] == "feed";
        if is_feed {
            if let Some(last) = out.last_mut().filter(|l| l["layout"] == "feed") {
                if let (Some(dst), Some(src)) = (last["items"].as_array_mut(), s["items"].as_array()) {
                    dst.extend(src.iter().cloned());
                    continue;
                }
            }
        }
        out.push(s);
    }
    out
}

/// Everything a batched metadata request can say about one URI.
enum Meta {
    Track(Track),
    Episode(Episode),
    Album(Album),
    Artist(Artist),
    Show(Show),
}

/// One page of a remembered list: its rows, the offset of the next page,
/// and the key the shell hands back to get it.
struct Page {
    rows: Vec<Value>,
    next: Option<usize>,
    key: String,
}

impl Core {
    fn connected(&self) -> Result<Session, ApiError> {
        self.session().ok_or(ApiError::NoToken)
    }

    /// Names, covers and durations for many URIs, a hundred per request.
    async fn resolve(&self, session: &Session, uris: &[String]) -> HashMap<String, Meta> {
        let mut out = HashMap::new();
        for chunk in uris.chunks(100) {
            let request = BatchedEntityRequest {
                entity_request: chunk
                    .iter()
                    .filter_map(|uri| {
                        let kind = match uri.split(':').nth(1)? {
                            "track" => ExtensionKind::TRACK_V4,
                            "episode" => ExtensionKind::EPISODE_V4,
                            "album" => ExtensionKind::ALBUM_V4,
                            "artist" => ExtensionKind::ARTIST_V4,
                            "show" => ExtensionKind::SHOW_V4,
                            _ => return None,
                        };
                        Some(EntityRequest {
                            entity_uri: uri.clone(),
                            query: vec![ExtensionQuery {
                                extension_kind: EnumOrUnknown::new(kind),
                                ..Default::default()
                            }],
                            ..Default::default()
                        })
                    })
                    .collect(),
                ..Default::default()
            };
            if request.entity_request.is_empty() {
                continue;
            }
            let response = match session.spclient().get_extended_metadata(request).await {
                Ok(r) => r,
                Err(e) => {
                    warn!("metadata batch failed: {e}");
                    continue;
                }
            };
            for array in &response.extended_metadata {
                for data in &array.extension_data {
                    let Some(any) = data.extension_data.as_ref() else { continue };
                    let uri = data.entity_uri.clone();
                    let meta = match uri.split(':').nth(1) {
                        Some("track") => Track::parse_from_bytes(&any.value).ok().map(Meta::Track),
                        Some("episode") => Episode::parse_from_bytes(&any.value).ok().map(Meta::Episode),
                        Some("album") => Album::parse_from_bytes(&any.value).ok().map(Meta::Album),
                        Some("artist") => Artist::parse_from_bytes(&any.value).ok().map(Meta::Artist),
                        Some("show") => Show::parse_from_bytes(&any.value).ok().map(Meta::Show),
                        _ => None,
                    };
                    if let Some(meta) = meta {
                        out.insert(uri, meta);
                    }
                }
            }
        }
        out
    }

    /// Rows for `uris`, in their order; `base` is the index of the first.
    async fn rows(&self, session: &Session, uris: &[String], base: usize) -> Vec<Value> {
        let metas = self.resolve(session, uris).await;
        uris.iter()
            .enumerate()
            .filter_map(|(i, uri)| match metas.get(uri)? {
                Meta::Track(t) => Some(track_row(uri, t, base + i)),
                Meta::Episode(e) => Some(episode_row(uri, e, base + i)),
                Meta::Album(a) => Some(album_row(uri, a)),
                Meta::Artist(a) => Some(artist_row(uri, a)),
                Meta::Show(s) => Some(show_row(uri, s)),
            })
            .collect()
    }

    /// A list of URIs is fetched once and paged through from memory.
    fn remember(&self, key: &str, uris: Vec<String>) -> Arc<Vec<String>> {
        let uris = Arc::new(uris);
        let mut cache = self.lists.lock();
        if cache.len() > 8 {
            cache.clear();
        }
        cache.insert(key.to_owned(), uris.clone());
        uris
    }

    fn recall(&self, key: &str) -> Option<Arc<Vec<String>>> {
        self.lists.lock().get(key).cloned()
    }

    async fn page_of(&self, session: &Session, key: &str, uris: &[String], offset: usize) -> Page {
        let start = offset.min(uris.len());
        let end = (start + PAGE).min(uris.len());
        Page {
            rows: self.rows(session, &uris[start..end], start).await,
            next: (end < uris.len()).then_some(end),
            key: format!("list:{key}"),
        }
    }

    // ---- sources ------------------------------------------------------------

    async fn collection(&self, session: &Session, set: &str) -> Result<Vec<pb::CollectionItem>, ApiError> {
        let mut headers = HeaderMap::new();
        headers.insert(CONTENT_TYPE, HeaderValue::from_static(COLLECTION_PROTO));
        headers.insert(ACCEPT, HeaderValue::from_static(COLLECTION_PROTO));
        let user = session.username();
        let mut token = String::new();
        let mut items = Vec::new();
        // A library of a few thousand items is a handful of pages.
        for _ in 0..20 {
            let body = pb::page_request(&user, set, &token, 300);
            let bytes = session
                .spclient()
                .request(&Method::POST, "/collection/v2/paging", Some(headers.clone()), Some(&body))
                .await?;
            let page = pb::parse_page(&bytes).ok_or_else(|| ApiError::Network("bad collection page".into()))?;
            items.extend(page.items.into_iter().filter(|i| !i.removed));
            if page.next_token.is_empty() {
                break;
            }
            token = page.next_token;
        }
        // Newest first, as every Spotify client shows a library.
        items.sort_by(|a, b| b.added_at.cmp(&a.added_at));
        Ok(items)
    }

    async fn playlist(&self, session: &Session, uri: &str, length: usize) -> Result<SelectedListContent, ApiError> {
        let id = uri.rsplit(':').next().unwrap_or(uri);
        let endpoint =
            format!("/playlist/v2/playlist/{id}?decorate=attributes,length,owner&from=0&length={length}");
        let bytes = session.spclient().request(&Method::GET, &endpoint, None, None).await?;
        SelectedListContent::parse_from_bytes(&bytes).map_err(|e| ApiError::Network(e.to_string()))
    }

    async fn context_uris(&self, session: &Session, uri: &str) -> Result<Vec<String>, ApiError> {
        let ctx = session.spclient().get_context(uri).await?;
        let mut uris: Vec<String> = ctx
            .pages
            .iter()
            .flat_map(|p| p.tracks.iter().map(|t| t.uri().to_owned()))
            .filter(|u| !u.is_empty())
            .collect();
        // Long contexts come in pages of their own.
        let mut next = ctx.pages.last().map(|p| p.next_page_url().to_owned()).unwrap_or_default();
        let mut guard = 0;
        while !next.is_empty() && guard < 20 {
            guard += 1;
            let bytes = session.spclient().get_next_page(&next).await?;
            let page: Value = serde_json::from_slice(&bytes).unwrap_or(Value::Null);
            if let Some(tracks) = page["tracks"].as_array() {
                uris.extend(tracks.iter().filter_map(|t| t["uri"].as_str().map(str::to_owned)));
            }
            next = page["next_page_url"].as_str().unwrap_or("").to_owned();
        }
        Ok(uris)
    }

    // ---- storage ------------------------------------------------------------

    /// What the app keeps on the phone: {"audio_bytes", "image_bytes",
    /// "offline_tracks"}.
    fn cache_info(&self) -> Value {
        let dir = self.data_dir();
        json!({
            "audio_bytes": dir_size(&dir.join("audio")),
            "image_bytes": dir_size(&dir.join("images")),
        })
    }

    /// Empties the audio cache, the pictures the core fetched and the list
    /// of tracks kept for offline listening. The sign-in stays.
    fn clear_cache(&self) -> Value {
        // What the offline player was playing is about to be gone.
        if self.offline.active() {
            self.offline.stop();
            self.audio.flush();
            self.events.emit("state", 0, &json!({"state": "stopped"}));
        }
        self.offline.forget_all();
        let dir = self.data_dir();
        let freed = clear_dir(&dir.join("audio")) + clear_dir(&dir.join("images"));
        info!("cache cleared, {freed} bytes");
        let mut v = self.cache_info();
        v["freed_bytes"] = json!(freed);
        v
    }

    // ---- images -------------------------------------------------------------

    /// A picture the shell could not load itself. XAML's BitmapImage goes
    /// through the system's network stack: no retry, and not through the
    /// proxy set in the app. The core's client does both. The picture is
    /// kept in LocalState/images, and the shell loads it from there.
    async fn fetch_image(&self, url: &str) -> Result<Value, ApiError> {
        if !(url.starts_with("https://") || url.starts_with("http://")) {
            return Err(ApiError::Status(400, "not a web address".into()));
        }
        let dir = self.data_dir().join("images");
        let name = format!("{:016x}", fnv1a(url.as_bytes()));
        let path = dir.join(&name);
        let reply = json!({"path": format!("images/{name}")});
        if let Ok(meta) = std::fs::metadata(&path) {
            // The DJ's picture, whose server allows no caching at all, is kept
            // here instead and fetched again once a week, so that a new design
            // does reach the app. The rest: kept.
            let age = meta.modified().ok().and_then(|m| m.elapsed().ok()).unwrap_or_default();
            if !uncacheable_host(url) || age < Duration::from_secs(7 * 24 * 3600) {
                return Ok(reply);
            }
        }
        let mut last = String::new();
        for attempt in 0..2u64 {
            if attempt > 0 {
                tokio::time::sleep(Duration::from_millis(700 * attempt)).await;
            }
            match self.http.get(url).timeout(Duration::from_secs(12)).send().await {
                Ok(r) if r.status().is_success() => match r.bytes().await {
                    Ok(bytes) if !bytes.is_empty() => {
                        let _ = std::fs::create_dir_all(&dir);
                        prune_images(&dir);
                        let tmp = dir.join(format!("{name}.part"));
                        std::fs::write(&tmp, &bytes)
                            .and_then(|_| std::fs::rename(&tmp, &path))
                            .map_err(|e| ApiError::Network(e.to_string()))?;
                        info!("image {url}: fetched by the core, {} bytes", bytes.len());
                        return Ok(reply);
                    }
                    Ok(_) => last = "empty".into(),
                    Err(e) => last = e.to_string(),
                },
                Ok(r) => {
                    let status = r.status().as_u16();
                    warn!("image {url}: {status}");
                    // Not there: no use asking again.
                    if (400..500).contains(&status) {
                        return Err(ApiError::Status(status, "image".into()));
                    }
                    last = status.to_string();
                }
                Err(e) => last = e.to_string(),
            }
        }
        warn!("image {url}: {last}");
        // An old copy is better than none.
        if path.exists() {
            return Ok(reply);
        }
        Err(ApiError::Network(last))
    }

    // ---- screens ------------------------------------------------------------

    /// Builds one screen. `kind` and `arg` come from the shell as is.
    pub async fn view(&'static self, kind: &str, arg: &str) -> Result<Value, ApiError> {
        info!("view {kind} {arg}");
        // These work without a connection.
        match kind {
            "image" => return self.fetch_image(arg).await,
            "offline" => return Ok(self.view_offline().await),
            "cache_info" => return Ok(self.cache_info()),
            "clear_cache" => return Ok(self.clear_cache()),
            "clear_history" => {
                self.history.clear();
                return Ok(json!({"cleared": true}));
            }
            // Works without a connection: the plays made here.
            "recent" => return self.view_recent().await,
            _ => {}
        }
        let session = self.connected()?;
        match kind {
            "dj_check" => {
                let available = self.dj_available(&session, arg).await?;
                Ok(json!({"available": available}))
            }
            "lyrics" => self.view_lyrics(&session, arg).await,
            "home" => match self.view_home_feed(&session, arg).await {
                Ok(v) => Ok(v),
                Err(e) => {
                    warn!("home feed unavailable, building home from spclient: {:?}", e.to_json());
                    self.view_home(&session).await
                }
            },
            "section" => self.view_section(&session, arg).await,
            "me" => self.view_me(&session).await,
            "liked_state" => {
                let liked = self.is_liked(&session, arg).await?;
                Ok(json!({"uri": arg, "liked": liked}))
            }
            "playlists" => {
                let mut rows = vec![liked_link(&tr("Ваша медиатека"))];
                rows.extend(self.rootlist(&session).await?);
                let mut v = page_view(&tr("Плейлисты"), "", "", rows, None, "");
                v["layout"] = json!("grid");
                Ok(v)
            }
            "liked" => {
                let context = format!("spotify:user:{}:collection", session.username());
                let uris = self.remember("liked", self.context_uris(&session, &context).await?);
                let page = self.page_of(&session, "liked", &uris, 0).await;
                let mut v = page_view(&tr("Любимые треки"), &tracks_word(uris.len()), &context, page.rows, page.next, &page.key);
                v["image"] = json!("ms-appx:///Assets/Liked.png");
                Ok(v)
            }
            "albums" | "artists" | "shows" | "later" => {
                let (set, title, filter) = match kind {
                    "albums" => ("collection", tr("Альбомы"), ":album:"),
                    "artists" => ("artist", tr("Исполнители"), ":artist:"),
                    "shows" => ("show", tr("Подкасты"), ":show:"),
                    _ => ("listenlater", tr("Слушать позже"), ":episode:"),
                };
                let uris: Vec<String> = self
                    .collection(&session, set)
                    .await?
                    .into_iter()
                    .map(|i| i.uri)
                    .filter(|u| u.contains(filter))
                    .collect();
                let uris = self.remember(kind, uris);
                let page = self.page_of(&session, kind, &uris, 0).await;
                let mut v = page_view(&title, "", "", page.rows, page.next, &page.key);
                if kind != "later" {
                    v["layout"] = json!("grid");
                }
                Ok(v)
            }
            "search" => self.view_search(&session, arg).await,
            "playlist" => self.view_playlist(&session, arg).await,
            "album" => self.view_album(&session, arg).await,
            "artist" => self.view_artist(&session, arg).await,
            "show" => self.view_show(&session, arg).await,
            "more" => {
                // arg is "<more_kind> <offset> <rows so far>"
                let mut parts = arg.splitn(3, ' ');
                let key = parts.next().unwrap_or("").trim_start_matches("list:").to_owned();
                let offset: usize = parts.next().and_then(|s| s.parse().ok()).unwrap_or(0);
                let uris = self
                    .recall(&key)
                    .ok_or_else(|| ApiError::Status(410, "list expired".into()))?;
                let page = self.page_of(&session, &key, &uris, offset).await;
                Ok(json!({
                    "items": page.rows,
                    "next": page.next.map(|n| json!(n.to_string())).unwrap_or(Value::Null),
                    "more_kind": page.key,
                }))
            }
            _ => Err(ApiError::Status(400, format!("unknown view {kind}"))),
        }
    }

    /// The account. The plan and the country come with the session; the
    /// display name needs the profile service, which on a phone's network
    /// could take forever -- so it is waited for a few seconds at most, and
    /// the one from last time (LocalState/profile.json) stands in.
    async fn view_me(&self, session: &Session) -> Result<Value, ApiError> {
        let user = session.username();
        let saved = self.data_dir().join("profile.json");
        let mut profile: Value = std::fs::read(&saved)
            .ok()
            .and_then(|b| serde_json::from_slice(&b).ok())
            .filter(|p: &Value| p["id"] == user.as_str())
            .unwrap_or(Value::Null);
        let fetch = session.spclient().get_user_profile(&user, Some(0), Some(0));
        match tokio::time::timeout(Duration::from_secs(6), fetch).await {
            Ok(Ok(bytes)) => {
                let p: Value = serde_json::from_slice(&bytes).unwrap_or(Value::Null);
                if let Some(name) = p["name"].as_str().filter(|n| !n.is_empty()) {
                    profile = json!({"id": user, "name": name, "image": p["image_url"]});
                    let _ = std::fs::write(&saved, profile.to_string());
                }
            }
            Ok(Err(e)) => warn!("profile: {e}"),
            Err(_) => warn!("profile: no answer in 6 s"),
        }
        Ok(json!({
            "name": profile["name"].as_str().unwrap_or(&user),
            "id": user,
            "country": session.country(),
            "image": profile["image"].clone(),
            // The user attribute the access point sends: "premium", "free"...
            "product": session.get_user_attribute("type").unwrap_or_default(),
        }))
    }

    async fn rootlist(&self, session: &Session) -> Result<Vec<Value>, ApiError> {
        let bytes = session.spclient().get_rootlist(0, Some(500)).await?;
        let list = SelectedListContent::parse_from_bytes(&bytes).map_err(|e| ApiError::Network(e.to_string()))?;
        let contents = &list.contents;
        let me = session.username();
        Ok(contents
            .items
            .iter()
            .zip(contents.meta_items.iter())
            .filter(|(item, _)| item.uri().starts_with("spotify:playlist:"))
            .map(|(item, meta)| {
                let owner = meta.owner_username();
                let by = if owner.is_empty() || owner == me {
                    String::new()
                } else if owner == "spotify" {
                    "Spotify · ".to_owned()
                } else {
                    format!("{owner} · ")
                };
                json!({
                    "kind": "playlist",
                    "uri": item.uri(),
                    "title": meta.attributes.name(),
                    "subtitle": format!("{by}{}", tracks_word(meta.length().max(0) as usize)),
                    "image": list_picture(&meta.attributes),
                })
            })
            .collect())
    }

    /// What the server has recorded as played: contexts (playlists, albums,
    /// artists) with the time each was last played, newest first. It covers
    /// the official apps only -- librespot's plays are not recorded.
    async fn recent_contexts(&self, session: &Session, limit: usize) -> Result<Vec<(String, i64)>, ApiError> {
        let endpoint = format!(
            "/recently-played/v3/user/{}/recently-played?format=json&offset=0&limit={limit}&filter=default,collection-new-episodes",
            session.username()
        );
        let bytes = session.spclient().request(&Method::GET, &endpoint, None, None).await?;
        let v: Value = serde_json::from_slice(&bytes).unwrap_or(Value::Null);
        let mut seen = std::collections::HashSet::new();
        Ok(v["playContexts"]
            .as_array()
            .map(|a| {
                a.iter()
                    .filter_map(|c| Some((c["uri"].as_str()?.to_owned(), c["lastPlayedTime"].as_i64().unwrap_or(0))))
                    .collect::<Vec<_>>()
            })
            .unwrap_or_default()
            .into_iter()
            .filter(|(u, _)| seen.insert(u.clone()))
            .collect())
    }

    /// Recently played contexts: playlists, albums, artists.
    async fn recent_rows(&self, session: &Session, limit: usize) -> Result<Vec<Value>, ApiError> {
        let uris: Vec<String> = self.recent_contexts(session, limit).await?.into_iter().map(|(u, _)| u).collect();
        Ok(self.context_rows(session, &uris).await)
    }

    /// "Недавно прослушанные": the tracks played here (history.rs), newest
    /// first, then the playlists and albums, the server's list and the ones
    /// played here merged by when each was last played.
    async fn view_recent(&self) -> Result<Value, ApiError> {
        let plays = self.history.plays();
        let now = crate::history::now_ms();
        let mut items = Vec::new();
        if !plays.is_empty() {
            items.push(header(&tr("Треки")));
            for (i, p) in plays.iter().take(100).enumerate() {
                let kind = if p.uri.starts_with("spotify:episode:") { "episode" } else { "track" };
                let when = crate::history::ago(p.played_at, now);
                items.push(json!({
                    "kind": kind,
                    "uri": p.uri,
                    "title": p.title,
                    "subtitle": if p.artist.is_empty() { when } else { format!("{} · {when}", p.artist) },
                    "album": p.album,
                    "image": if p.cover.is_empty() { Value::Null } else { json!(p.cover) },
                    "duration_ms": p.duration_ms,
                    "playable": true,
                    "index": i,
                }));
            }
        }
        let session = self.session();
        let remote = match &session {
            Some(s) => self.recent_contexts(s, 50).await.unwrap_or_else(|e| {
                warn!("recently played unavailable: {:?}", e.to_json());
                Vec::new()
            }),
            None => Vec::new(),
        };
        if let Some(s) = &session {
            let uris: Vec<String> =
                crate::history::merged_contexts(&plays, &remote).into_iter().map(|(u, _)| u).take(20).collect();
            let rows = self.context_rows(s, &uris).await;
            if !rows.is_empty() {
                items.push(header(&tr("Плейлисты и альбомы")));
                items.extend(rows);
            }
        }
        let subtitle = if plays.is_empty() {
            tr("Здесь появятся прослушанные треки")
        } else {
            tr("История этого приложения хранится на телефоне")
        };
        Ok(page_view(&tr("Недавно прослушанные"), &subtitle, "", items, None, ""))
    }

    /// Rows for context URIs, in the order given.
    async fn context_rows(&self, session: &Session, uris: &[String]) -> Vec<Value> {
        // Albums, artists and shows resolve in one batch; playlists one by one.
        let mut metas = self.resolve(session, uris).await;
        let mut rows = Vec::new();
        for uri in uris {
            if uri.starts_with("spotify:playlist:") {
                if let Ok(p) = self.playlist(session, uri, 0).await {
                    rows.push(json!({"kind": "playlist", "uri": uri, "title": p.attributes.name(),
                                     "subtitle": tr("Плейлист"), "image": list_picture(&p.attributes)}));
                }
            } else if uri.ends_with(":collection") {
                rows.push(liked_link(&tr("Плейлист")));
            } else if let Some(meta) = metas.remove(uri) {
                rows.push(match meta {
                    Meta::Album(a) => album_row(uri, &a),
                    Meta::Artist(a) => artist_row(uri, &a),
                    Meta::Show(s) => show_row(uri, &s),
                    Meta::Track(t) => track_row(uri, &t, 0),
                    Meta::Episode(e) => episode_row(uri, &e, 0),
                });
            }
        }
        rows
    }

    async fn view_home(&self, session: &Session) -> Result<Value, ApiError> {
        let (recent, playlists) = tokio::join!(self.recent_rows(session, 12), self.rootlist(session));
        let mut items = vec![liked_link(&tr("Ваша медиатека"))];
        match recent {
            Ok(rows) if !rows.is_empty() => {
                items.push(header(&tr("Недавно прослушанные")));
                items.extend(rows.into_iter().filter(|r| r["uri"] != "view:liked").take(8));
            }
            Ok(_) => {}
            Err(e) => warn!("recently played unavailable: {:?}", e.to_json()),
        }
        match playlists {
            Ok(rows) => {
                items.push(header(&tr("Ваши плейлисты")));
                items.extend(rows);
            }
            Err(e) if items.len() <= 1 => return Err(e),
            Err(_) => {}
        }
        Ok(page_view(&tr("Главная"), "", "", items, None, ""))
    }

    /// The personalised home feed, as the apps show it. `facet` is one of the
    /// feed's own chips ("music-chip", "podcasts-chip"), or empty for all.
    async fn view_home_feed(&'static self, session: &Session, facet: &str) -> Result<Value, ApiError> {
        let mut vars = graphql::home_variables(&self.time_zone(), 12);
        vars["facet"] = json!(facet);
        let data = self
            .pathfinder
            .query(&self.http, session, &self.language(), "home", vars)
            .await?;
        let sections = data["home"]["sectionContainer"]["sections"]["items"]
            .as_array()
            .ok_or_else(|| ApiError::Network("no sections in the home feed".into()))?;
        let items = join_feed(sections.iter().filter_map(gql_section).collect());
        if items.is_empty() {
            return Err(ApiError::Network("empty home feed".into()));
        }
        // Find out in the background whether the DJ on this page is
        // personal, so a tap on it is answered at once.
        let dj_tiles: Vec<String> = items
            .iter()
            .flat_map(|s| s["items"].as_array().cloned().unwrap_or_default())
            .filter(|t| t["dj"] == true)
            .filter_map(|t| t["uri"].as_str().map(str::to_owned))
            .collect();
        for uri in dj_tiles {
            let session = session.clone();
            self.rt.spawn(async move {
                let _ = self.dj_available(&session, &uri).await;
            });
        }
        let fallback = tr("Главная");
        let greeting = data["home"]["greeting"]["transformedLabel"].as_str().unwrap_or(&fallback);
        let mut chips = vec![json!({"id": "", "label": tr("Все")})];
        for chip in data["home"]["homeChips"].as_array().into_iter().flatten() {
            if let (Some(id), Some(label)) = (chip["id"].as_str(), chip["label"]["transformedLabel"].as_str()) {
                chips.push(json!({"id": id, "label": label}));
            }
        }
        let mut v = page_view(greeting, "", "", items, None, "");
        v["chips"] = json!(chips);
        v["facet"] = json!(facet);
        Ok(v)
    }

    /// Whether the DJ playlist `uri` plays a personal session for this
    /// account. Asked once per run; the answer takes the session's seconds.
    pub async fn dj_available(&self, session: &Session, uri: &str) -> Result<bool, ApiError> {
        if let Some(known) = self.dj_known(uri) {
            return Ok(known);
        }
        let url = dj::lexicon_url(session, uri)
            .await
            .ok_or_else(|| ApiError::Unavailable("dj".into()))?;
        let seg = dj::fetch(session, &url).await?;
        let available = !seg.generic && !seg.uris.is_empty();
        self.remember_dj(&url, uri, &seg);
        self.set_dj_known(uri, available);
        Ok(available)
    }

    /// Lyrics of a track, line by line with their start times when Spotify
    /// has them synced.
    async fn view_lyrics(&self, session: &Session, uri: &str) -> Result<Value, ApiError> {
        let id = SpotifyId::from_base62(uri.rsplit(':').next().unwrap_or(uri))
            .map_err(|_| ApiError::Status(400, "not a track".into()))?;
        let bytes = session.spclient().get_lyrics(&id).await?;
        let v: Value = serde_json::from_slice(&bytes).map_err(|e| ApiError::Network(e.to_string()))?;
        let l = &v["lyrics"];
        let synced = l["syncType"] == "LINE_SYNCED" || l["syncType"] == "SYLLABLE_SYNCED";
        let lines: Vec<Value> = l["lines"]
            .as_array()
            .map(|a| {
                a.iter()
                    .map(|line| {
                        let t = line["startTimeMs"]
                            .as_str()
                            .and_then(|s| s.parse::<u64>().ok())
                            .or(line["startTimeMs"].as_u64())
                            .unwrap_or(0);
                        json!({"t": t, "text": line["words"].as_str().unwrap_or("")})
                    })
                    .collect()
            })
            .unwrap_or_default();
        if lines.is_empty() {
            return Err(ApiError::Status(404, "no lyrics".into()));
        }
        Ok(json!({
            "uri": uri,
            "synced": synced,
            "lines": lines,
            "provider": l["providerDisplayName"].as_str().or(l["provider"].as_str()).unwrap_or(""),
            // The colour the apps paint the lyrics screen in, ARGB as a signed int.
            "background": v["colors"]["background"].clone(),
        }))
    }

    /// "Показать все" of a home section.
    async fn view_section(&self, session: &Session, uri: &str) -> Result<Value, ApiError> {
        let mut vars = graphql::home_variables(&self.time_zone(), 60);
        vars["uri"] = json!(uri);
        vars["sectionItemsOffset"] = json!(0);
        let data = self
            .pathfinder
            .query(&self.http, session, &self.language(), "homeSection", vars)
            .await?;
        let s = data["homeSections"]["sections"]
            .as_array()
            .and_then(|a| a.first())
            .ok_or_else(|| ApiError::Status(404, "section".into()))?;
        let title = s["data"]["title"]["transformedLabel"].as_str().map(str::to_owned).unwrap_or_else(|| tr("Подборка"));
        let items: Vec<Value> = s["sectionItems"]["items"]
            .as_array()
            .map(|a| a.iter().filter_map(gql_tile).collect())
            .unwrap_or_default();
        let mut v = page_view(&title, "", "", items, None, "");
        v["layout"] = json!("grid");
        Ok(v)
    }

    /// The DJ's screen: what the DJ has lined up, and a button to start it.
    async fn view_dj(&self, session: &Session, uri: &str, url: &str, p: &SelectedListContent) -> Result<Value, ApiError> {
        let seg = dj::fetch(session, url).await?;
        self.remember_dj(url, uri, &seg);
        self.set_dj_known(uri, !seg.generic && !seg.uris.is_empty());
        if seg.generic {
            return Err(ApiError::Unavailable("dj".into()));
        }
        let rows = self.rows(session, &seg.uris, 0).await;
        let name = if p.attributes.name().is_empty() { "DJ" } else { p.attributes.name() };
        let mut v = page_view(name, &tr("Ваш ИИ-диджей: музыка и комментарии, подобранные для вас"), uri, rows, None, "");
        v["image"] = list_picture(&p.attributes);
        if v["image"].is_null() {
            v["image"] = json!("ms-appx:///Assets/DJ.png");
        }
        v["dj"] = json!(true);
        if seg.generic {
            v["dj_generic"] = json!(true);
            v["subtitle"] = json!(tr("DJ не включён для вашего аккаунта"));
        }
        if let Some(line) = seg.uris.first().and_then(|u| seg.intro.get(u)) {
            v["description"] = json!(line.text);
        }
        Ok(v)
    }

    async fn view_search(&self, session: &Session, q: &str) -> Result<Value, ApiError> {
        let q = q.trim();
        if q.is_empty() {
            return Ok(page_view(&tr("Поиск"), "", "", vec![], None, ""));
        }
        let encoded: String = form_urlencoded::byte_serialize(q.as_bytes()).collect();
        let tracks = self.context_uris(session, &format!("spotify:search:{encoded}")).await?;
        let metas = self.resolve(session, &tracks).await;
        // The search context holds tracks. The artists and albums of the best
        // of them are what someone searching usually meant, so they are shown
        // as well.
        let mut artists = Vec::new();
        let mut albums = Vec::new();
        for uri in tracks.iter().take(10) {
            if let Some(Meta::Track(t)) = metas.get(uri) {
                if let Some(a) = t.artist.first().and_then(|a| gid_uri("artist", &a.gid)) {
                    if !artists.contains(&a) {
                        artists.push(a);
                    }
                }
                if let Some(a) = t.album.as_ref().and_then(|a| gid_uri("album", &a.gid)) {
                    if !albums.contains(&a) {
                        albums.push(a);
                    }
                }
            }
        }
        artists.truncate(3);
        albums.truncate(4);
        let mut others = artists.clone();
        others.extend(albums.iter().cloned());
        let other_meta = self.resolve(session, &others).await;

        let mut items = Vec::new();
        let artist_rows: Vec<Value> = artists
            .iter()
            .filter_map(|u| match other_meta.get(u) {
                Some(Meta::Artist(a)) => Some(artist_row(u, a)),
                _ => None,
            })
            .collect();
        if !artist_rows.is_empty() {
            items.push(section(&tr("Исполнители"), None, artist_rows));
        }
        let track_rows: Vec<Value> = tracks
            .iter()
            .enumerate()
            .filter_map(|(i, u)| match metas.get(u) {
                Some(Meta::Track(t)) => Some(track_row(u, t, i)),
                Some(Meta::Episode(e)) => Some(episode_row(u, e, i)),
                _ => None,
            })
            .collect();
        if !track_rows.is_empty() {
            items.push(header(&tr("Треки")));
            items.extend(track_rows);
        }
        let album_rows: Vec<Value> = albums
            .iter()
            .filter_map(|u| match other_meta.get(u) {
                Some(Meta::Album(a)) => Some(album_row(u, a)),
                _ => None,
            })
            .collect();
        if !album_rows.is_empty() {
            items.push(section(&tr("Альбомы"), None, album_rows));
        }
        // No context: a tapped result plays with the other found tracks.
        Ok(page_view(&format!("«{q}»"), &tr("Результаты поиска"), "", items, None, ""))
    }

    async fn view_playlist(&self, session: &Session, uri: &str) -> Result<Value, ApiError> {
        let p = self.playlist(session, uri, 10000).await?;
        if p.contents.items.is_empty() {
            if let Some(url) = dj::lexicon_url(session, uri).await {
                if self.dj_known(uri) == Some(false) {
                    return Err(ApiError::Unavailable("dj".into()));
                }
                return self.view_dj(session, uri, &url, &p).await;
            }
        }
        let uris: Vec<String> = p.contents.items.iter().map(|i| i.uri().to_owned()).collect();
        let owner = match p.owner_username() {
            "spotify" => "Spotify".to_owned(),
            o if o == session.username() => tr("Вы"),
            o => o.to_owned(),
        };
        let count = if p.length() > 0 { p.length() as usize } else { uris.len() };
        let key = format!("playlist:{uri}");
        let uris = self.remember(&key, uris);
        let page = self.page_of(session, &key, &uris, 0).await;
        let name = if p.attributes.name().is_empty() { tr("Плейлист") } else { p.attributes.name().to_owned() };
        let mut v = page_view(&name, &format!("{owner} · {}", tracks_word(count)), uri, page.rows, page.next, &page.key);
        v["image"] = list_picture(&p.attributes);
        v["description"] = json!(strip_html(p.attributes.description()));
        Ok(v)
    }

    async fn view_album(&self, session: &Session, uri: &str) -> Result<Value, ApiError> {
        let mut metas = self.resolve(session, &[uri.to_owned()]).await;
        let Some(Meta::Album(a)) = metas.remove(uri) else {
            return Err(ApiError::Status(404, "album".into()));
        };
        let tracks: Vec<String> = a
            .disc
            .iter()
            .flat_map(|d| d.track.iter())
            .filter_map(|t| gid_uri("track", &t.gid))
            .collect();
        let cover = group_url(&a.cover_group, false);
        let mut rows = self.rows(session, &tracks, 0).await;
        for row in &mut rows {
            row["image"] = cover.clone();
        }
        let year = a
            .date
            .as_ref()
            .map(|d| d.year())
            .filter(|y| *y > 0)
            .map(|y| format!(" · {y}"))
            .unwrap_or_default();
        let artists = a.artist.iter().map(|x| x.name()).collect::<Vec<_>>().join(", ");
        let subtitle = format!("{} · {artists}{year} · {}", album_kind(&a), tracks_word(tracks.len()));
        let mut v = page_view(a.name(), &subtitle, uri, rows, None, "");
        v["image"] = group_url(&a.cover_group, true);
        if let Some(artist) = a.artist.first().and_then(|x| gid_uri("artist", &x.gid)) {
            v["artist_uri"] = json!(artist);
        }
        Ok(v)
    }

    async fn view_artist(&self, session: &Session, uri: &str) -> Result<Value, ApiError> {
        let mut metas = self.resolve(session, &[uri.to_owned()]).await;
        let Some(Meta::Artist(a)) = metas.remove(uri) else {
            return Err(ApiError::Status(404, "artist".into()));
        };
        let country = session.country();
        let top = a
            .top_track
            .iter()
            .find(|t| t.country() == country)
            .or_else(|| a.top_track.first());
        let top_uris: Vec<String> = top
            .map(|t| t.track.iter().filter_map(|t| gid_uri("track", &t.gid)).take(10).collect())
            .unwrap_or_default();
        // One album per group entry: the first is the version for this market.
        let mut album_uris: Vec<String> = Vec::new();
        for group in a.album_group.iter().chain(a.single_group.iter()).chain(a.compilation_group.iter()) {
            if let Some(u) = group.album.first().and_then(|al| gid_uri("album", &al.gid)) {
                album_uris.push(u);
            }
        }
        album_uris.truncate(40);
        let mut all = top_uris.clone();
        all.extend(album_uris.iter().cloned());
        let metas = self.resolve(session, &all).await;

        let mut items = Vec::new();
        let tracks: Vec<Value> = top_uris
            .iter()
            .enumerate()
            .filter_map(|(i, u)| match metas.get(u) {
                Some(Meta::Track(t)) => Some(track_row(u, t, i)),
                _ => None,
            })
            .collect();
        if !tracks.is_empty() {
            items.push(header(&tr("Популярные треки")));
            items.extend(tracks);
        }
        let mut albums: Vec<(i32, Value)> = album_uris
            .iter()
            .filter_map(|u| match metas.get(u) {
                Some(Meta::Album(al)) => {
                    Some((al.date.as_ref().map(|d| d.year()).unwrap_or(0), album_row(u, al)))
                }
                _ => None,
            })
            .collect();
        albums.sort_by(|x, y| y.0.cmp(&x.0));
        if !albums.is_empty() {
            items.push(section(&tr("Дискография"), None, albums.into_iter().map(|(_, v)| v).collect()));
        }
        let mut v = page_view(a.name(), &tr("Исполнитель"), uri, items, None, "");
        v["image"] = artist_image(&a, true);
        Ok(v)
    }

    async fn view_show(&self, session: &Session, uri: &str) -> Result<Value, ApiError> {
        let mut metas = self.resolve(session, &[uri.to_owned()]).await;
        let Some(Meta::Show(s)) = metas.remove(uri) else {
            return Err(ApiError::Status(404, "show".into()));
        };
        let episodes: Vec<String> = s.episode.iter().filter_map(|e| gid_uri("episode", &e.gid)).collect();
        let key = format!("show:{uri}");
        let episodes = self.remember(&key, episodes);
        let page = self.page_of(session, &key, &episodes, 0).await;
        let mut v = page_view(s.name(), s.publisher(), uri, page.rows, page.next, &page.key);
        v["image"] = group_url(&s.cover_image, true);
        v["description"] = json!(strip_html(s.description()));
        Ok(v)
    }

    /// Whether a track is in "Любимые треки". spclient has no single-item
    /// question for this, so the whole set is read once (a few pages of the
    /// library) and kept, refreshed every ten minutes -- another device may
    /// have changed it -- and kept up to date by library_write.
    async fn is_liked(&self, session: &Session, uri: &str) -> Result<bool, ApiError> {
        let fresh = self
            .liked
            .lock()
            .as_ref()
            .filter(|(at, _)| at.elapsed() < Duration::from_secs(600))
            .map(|(_, set)| set.contains(uri));
        if let Some(liked) = fresh {
            return Ok(liked);
        }
        let set: std::collections::HashSet<String> = self
            .collection(session, "collection")
            .await?
            .into_iter()
            .map(|i| i.uri)
            .filter(|u| u.starts_with("spotify:track:") || u.starts_with("spotify:episode:"))
            .collect();
        let liked = set.contains(uri);
        *self.liked.lock() = Some((std::time::Instant::now(), set));
        Ok(liked)
    }

    // ---- changes --------------------------------------------------------------

    /// Adds to or removes from a library set: "collection" for tracks and
    /// albums, "artist" for followed artists.
    pub async fn library_write(&self, set: &str, uri: &str, remove: bool) -> Result<(), ApiError> {
        let session = self.connected()?;
        let mut headers = HeaderMap::new();
        headers.insert(CONTENT_TYPE, HeaderValue::from_static(COLLECTION_PROTO));
        let now = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        let body = pb::write_request(&session.username(), set, uri, now, remove);
        session
            .spclient()
            .request(&Method::POST, "/collection/v2/write", Some(headers), Some(&body))
            .await?;
        // The liked list is remembered; it has changed.
        self.lists.lock().remove("liked");
        if set == "collection" {
            if let Some((_, liked)) = self.liked.lock().as_mut() {
                if remove {
                    liked.remove(uri);
                } else {
                    liked.insert(uri.to_owned());
                }
            }
        }
        Ok(())
    }

    // ---- the public Web API, for callers that want it anyway ---------------

    /// GET against the Web API, with one retry after a 401 (token refreshed)
    /// and one after a 429 (Retry-After honoured, up to ten seconds).
    pub async fn api_get(&self, path_or_url: &str) -> Result<Value, ApiError> {
        let url = if path_or_url.starts_with("https://") {
            path_or_url.to_owned()
        } else {
            format!("{API}{path_or_url}")
        };
        let mut retried_auth = false;
        let mut retried_rate = false;
        loop {
            let token = self.web_token().await.ok_or(ApiError::NoToken)?;
            let resp = self
                .http
                .get(&url)
                .bearer_auth(&token)
                .header("Accept-Language", self.language())
                .send()
                .await
                .map_err(|e| ApiError::Network(e.to_string()))?;
            let status = resp.status().as_u16();
            if status == 401 && !retried_auth {
                retried_auth = true;
                self.tokens.invalidate_access();
                continue;
            }
            if status == 429 && !retried_rate {
                retried_rate = true;
                let wait = resp
                    .headers()
                    .get("retry-after")
                    .and_then(|v| v.to_str().ok())
                    .and_then(|v| v.parse::<u64>().ok())
                    .unwrap_or(2)
                    .min(10);
                warn!("web api rate limited, retrying in {wait}s");
                tokio::time::sleep(Duration::from_secs(wait)).await;
                continue;
            }
            let body = resp.bytes().await.map_err(|e| ApiError::Network(e.to_string()))?;
            if !(200..300).contains(&status) {
                let text = String::from_utf8_lossy(&body).chars().take(300).collect();
                return Err(ApiError::Status(status, text));
            }
            if body.is_empty() {
                return Ok(Value::Null);
            }
            return serde_json::from_slice(&body).map_err(|e| ApiError::Network(e.to_string()));
        }
    }

    async fn web_token(&self) -> Option<String> {
        if let Some(t) = self.tokens.access_token(&self.http).await {
            return Some(t);
        }
        let session = self.session()?;
        session.login5().auth_token().await.ok().map(|t| t.access_token)
    }
}

fn strip_html(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut in_tag = false;
    for ch in s.chars() {
        match ch {
            '<' => in_tag = true,
            '>' => in_tag = false,
            c if !in_tag => out.push(c),
            _ => {}
        }
    }
    out.replace("&amp;", "&")
        .replace("&quot;", "\"")
        .replace("&#x27;", "'")
        .replace("&#39;", "'")
        .replace("&lt;", "<")
        .replace("&gt;", ">")
}

#[cfg(test)]
mod tests {
    use super::*;
    use librespot_protocol::metadata::{Image, image::Size};

    fn image(size: Size, id: u8) -> Image {
        let mut i = Image::new();
        i.size = Some(EnumOrUnknown::new(size));
        i.file_id = Some(vec![id; 20]);
        i
    }

    #[test]
    fn images_are_picked_by_size() {
        let group = vec![image(Size::SMALL, 1), image(Size::DEFAULT, 2), image(Size::LARGE, 3)];
        assert_eq!(image_url(&group, false), json!(format!("https://i.scdn.co/image/{}", "02".repeat(20))));
        assert_eq!(image_url(&group, true), json!(format!("https://i.scdn.co/image/{}", "03".repeat(20))));
        assert_eq!(image_url(&[], false), Value::Null);
    }

    #[test]
    fn gids_become_uris() {
        let gid: Vec<u8> = (0..16).map(|i| (i * 17) as u8).collect();
        let uri = gid_uri("track", &Some(gid)).unwrap();
        assert!(uri.starts_with("spotify:track:"));
        assert_eq!(uri.len(), "spotify:track:".len() + 22);
    }

    #[test]
    fn russian_plurals() {
        assert_eq!(tracks_word(1), "1 трек");
        assert_eq!(tracks_word(3), "3 трека");
        assert_eq!(tracks_word(11), "11 треков");
        assert_eq!(tracks_word(22), "22 трека");
        assert_eq!(tracks_word(25), "25 треков");
    }

    #[test]
    fn the_dj_is_kept_by_the_app_and_mixes_are_not() {
        assert!(!uncacheable_host("https://seed-mix-image.spotifycdn.com/v7/img/desc/x/square"));
        assert!(uncacheable_host("https://lexicon-assets.spotifycdn.com/DJ-Beta-CoverArt-300.jpg"));
        assert!(!uncacheable_host("https://i.scdn.co/image/ab67616d00001e02"));
    }

    #[test]
    fn image_names_are_stable() {
        assert_eq!(fnv1a(b""), 0xcbf29ce484222325);
        assert_eq!(fnv1a(b"a"), 0xaf63dc4c8601ec8c);
    }

    #[test]
    fn feed_sections_are_joined() {
        let feed = |t: &str| json!({"kind": "section", "layout": "feed", "items": [{"title": t}]});
        let other = json!({"kind": "section", "items": [{"title": "x"}]});
        let joined = join_feed(vec![feed("a"), feed("b"), other.clone(), feed("c")]);
        assert_eq!(joined.len(), 3);
        assert_eq!(joined[0]["items"].as_array().unwrap().len(), 2);
        assert_eq!(joined[2]["items"][0]["title"], "c");
    }

    #[test]
    fn html_is_stripped() {
        assert_eq!(strip_html("<a href=x>Hi</a> &amp; bye"), "Hi & bye");
    }
}
