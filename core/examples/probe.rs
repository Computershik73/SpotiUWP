//! Investigation tool, host only: connects with the credentials a desktop
//! preview stored (tools/desktop-preview.sh) and reports which spclient
//! endpoints answer for this account. Read-only.
//!
//!     cargo +nightly run --release --example probe --target x86_64-pc-windows-msvc -- <LocalState dir>

use std::path::PathBuf;

use http::{HeaderMap, HeaderValue, header::CONTENT_TYPE};

fn proto_headers() -> HeaderMap {
    let mut h = HeaderMap::new();
    h.insert(CONTENT_TYPE, HeaderValue::from_static("application/vnd.collection-v2.spotify.proto"));
    h.insert(http::header::ACCEPT, HeaderValue::from_static("application/vnd.collection-v2.spotify.proto"));
    h
}
use http::Method;
use librespot_core::{cache::Cache, config::SessionConfig, session::Session};
use librespot_protocol::extended_metadata::{BatchedEntityRequest, EntityRequest, ExtensionQuery};
use librespot_protocol::extension_kind::ExtensionKind;
use librespot_protocol::metadata::{Album, Track};
use librespot_protocol::playlist4_external::SelectedListContent;
use protobuf::{EnumOrUnknown, Message};
use spotifycore::pb;

#[tokio::main(flavor = "multi_thread", worker_threads = 2)]
async fn main() {
    let dir = PathBuf::from(std::env::args().nth(1).expect("LocalState dir"));
    let device_id = std::fs::read_to_string(dir.join("device_id")).unwrap().trim().to_owned();
    let cache = Cache::new(Some(dir.clone()), None, None, None).unwrap();
    let creds = cache.credentials().expect("no stored credentials");
    let session = Session::new(SessionConfig { device_id, ..SessionConfig::default() }, None);
    session.connect(creds, false).await.expect("connect");
    let user = session.username();
    let sp = session.spclient();

    for set in ["collection", "artist", "show", "listenlater", "albums", "ylpin"] {
        let body = pb::page_request(&user, set, "", 5);
        let r = sp
            .request(&Method::POST, "/collection/v2/paging", Some(proto_headers()), Some(&body))
            .await;
        match r {
            Ok(b) => match pb::parse_page(&b) {
                Some(p) => println!(
                    "collection set {set}: {} items, next {:?}, first {:?}",
                    p.items.len(),
                    !p.next_token.is_empty(),
                    p.items.iter().take(3).map(|i| i.uri.as_str()).collect::<Vec<_>>()
                ),
                None => println!("collection set {set}: unparsable {} bytes", b.len()),
            },
            Err(e) => println!("collection set {set}: {e}"),
        }
    }

    let rp = format!("/recently-played/v3/user/{user}/recently-played?format=json&offset=0&limit=5&filter=default,collection-new-episodes");
    match sp.request(&Method::GET, &rp, None, None).await {
        Ok(b) => println!("recently played: {}", String::from_utf8_lossy(&b).chars().take(300).collect::<String>()),
        Err(e) => println!("recently played: {e}"),
    }

    // Batched metadata: three tracks in one request.
    let uris = ["spotify:track:4uLU6hMCjMI75M1A2tKUQC", "spotify:track:3xtPQCHJQ3o70PeVAaZSG2", "spotify:album:6i6folBtxKV28WX3msQ4FE"];
    let req = BatchedEntityRequest {
        entity_request: uris
            .iter()
            .map(|u| EntityRequest {
                entity_uri: u.to_string(),
                query: vec![ExtensionQuery {
                    extension_kind: EnumOrUnknown::new(if u.contains(":album:") { ExtensionKind::ALBUM_V4 } else { ExtensionKind::TRACK_V4 }),
                    ..Default::default()
                }],
                ..Default::default()
            })
            .collect(),
        ..Default::default()
    };
    match sp.get_extended_metadata(req).await {
        Ok(res) => {
            for arr in &res.extended_metadata {
                for d in &arr.extension_data {
                    let Some(any) = d.extension_data.as_ref() else { continue };
                    if d.entity_uri.contains(":album:") {
                        if let Ok(a) = Album::parse_from_bytes(&any.value) {
                            let tracks: usize = a.disc.iter().map(|d| d.track.len()).sum();
                            let named = a.disc.first().and_then(|d| d.track.first()).map(|t| t.name().to_owned());
                            println!("album {} '{}' {} tracks, first track name in album msg: {:?}, cover files {}", d.entity_uri, a.name(), tracks, named, a.cover_group.image.len());
                        }
                    } else if let Ok(t) = Track::parse_from_bytes(&any.value) {
                        println!("track {} '{}' by {:?}, album '{}', {} ms, covers {}", d.entity_uri, t.name(), t.artist.iter().map(|a| a.name()).collect::<Vec<_>>(), t.album.name(), t.duration(), t.album.cover_group.image.len());
                    }
                }
            }
        }
        Err(e) => println!("batched metadata: {e}"),
    }

    // A playlist's own attributes and first items.
    match sp.request(&Method::GET, "/playlist/v2/playlist/37i9dQZF1DXcBWIGoYBM5M?decorate=attributes,length,owner&from=0&length=3", None, None).await {
        Ok(b) => {
            if let Ok(p) = SelectedListContent::parse_from_bytes(&b) {
                let a = &p.attributes;
                println!(
                    "playlist '{}' length {} owner {} desc {:?} picture {} bytes, sizes {:?}, items {}",
                    a.name(), p.length(), p.owner_username(), a.description().chars().take(40).collect::<String>(),
                    a.picture().len(), a.picture_size.iter().map(|s| s.url()).collect::<Vec<_>>(), p.contents.items.len()
                );
            }
        }
        Err(e) => println!("playlist: {e}"),
    }

    // Search beyond tracks.
    for q in ["spotify:search:queen"] {
        if let Ok(ctx) = sp.get_context(q).await {
            println!("search context: pages {} restrictions {:?} metadata {:?}", ctx.pages.len(), ctx.restrictions.is_some(), ctx.metadata.keys().collect::<Vec<_>>());
        }
    }
    let sv = "/searchview/km/v4/search/queen?limit=5&entityVersion=2&catalogue=premium&country=DE&locale=en&username=".to_owned() + &user;
    match sp.request(&Method::GET, &sv, None, None).await {
        Ok(b) => println!("searchview: {}", String::from_utf8_lossy(&b).chars().take(400).collect::<String>()),
        Err(e) => println!("searchview: {e}"),
    }
    session.shutdown();
}
