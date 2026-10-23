//! The AI DJ.
//!
//! The DJ is a playlist (spotify:playlist:37i9dQZF1EYkqdzj48dyYq for most
//! accounts) whose ordinary context is empty -- which is why it showed "0
//! треков". Its context metadata names a second service instead,
//! `lexicon_context_url`: the DJ session, an endless context paged a segment
//! at a time. Its tracks carry the DJ's lines as SSML in their metadata
//! (`narration.intro.ssml` before a track, `narration.outro.ssml` after);
//! the official apps synthesise the voice themselves, so the shell does the
//! same with the phone's speech synthesiser.
//!
//! librespot's context resolver does not know the DJ session, so it is
//! resolved here and played as a list of tracks, topped up with the next
//! segment as the queue runs low.
//!
//! For accounts the DJ is not enabled for (the official apps then refuse to
//! open it), the session still answers -- with the same stock segments for
//! everyone, their ids starting "XX-" ("XX-Segment-74000", "From the past":
//! the same 2010s hits whatever the listener plays). That is marked
//! `generic`, so the shell can say the DJ is not personal on this account
//! rather than pass Spotify's filler off as a selection.

use std::collections::HashMap;

use http::Method;
use librespot_core::session::Session;
use log::{info, warn};
use parking_lot::Mutex;
use serde_json::Value;

use crate::views::ApiError;

/// One line the DJ says.
#[derive(Clone, Debug)]
pub struct Narration {
    pub text: String,
    pub lang: String,
}

#[derive(Default)]
pub struct DjState {
    /// The DJ playlist this session belongs to.
    pub context: String,
    /// spclient path of the session itself, asked again when the next
    /// segment brings nothing new.
    pub base: String,
    /// Every track handed to the player, in order.
    pub uris: Vec<String>,
    /// spclient path of the next segment.
    pub next: Option<String>,
    pub intro: HashMap<String, Narration>,
    pub outro: HashMap<String, Narration>,
    pub fetching: bool,
    pub generic: bool,
}

#[derive(Clone)]
pub struct Segment {
    pub uris: Vec<String>,
    pub next: Option<String>,
    pub intro: HashMap<String, Narration>,
    pub outro: HashMap<String, Narration>,
    pub title: String,
    /// Every track is from a stock "XX-" segment: the DJ is not personal.
    pub generic: bool,
}

/// "hm://lexicon-session-provider/..." is served by spclient under the same
/// path.
fn spclient_path(hm: &str) -> String {
    let path = hm.strip_prefix("hm:/").unwrap_or(hm);
    if path.starts_with('/') { path.to_owned() } else { format!("/{path}") }
}

/// Plain text out of the DJ's SSML: tags go, entities are decoded, and the
/// `<entity>` elements keep their spoken text.
pub fn ssml_to_text(ssml: &str) -> (String, String) {
    let lang = ssml
        .find("xml:lang=\"")
        .map(|at| &ssml[at + 10..])
        .and_then(|rest| rest.find('"').map(|end| rest[..end].to_owned()))
        .unwrap_or_else(|| "en-US".to_owned());
    let mut out = String::with_capacity(ssml.len());
    let mut in_tag = false;
    for ch in ssml.chars() {
        match ch {
            '<' => in_tag = true,
            '>' => {
                in_tag = false;
                out.push(' ');
            }
            c if !in_tag => out.push(c),
            _ => {}
        }
    }
    let text = out
        .replace("&amp;", "&")
        .replace("&apos;", "'")
        .replace("&#39;", "'")
        .replace("&quot;", "\"")
        .replace("&lt;", "<")
        .replace("&gt;", ">");
    let text = text.split_whitespace().collect::<Vec<_>>().join(" ");
    // Punctuation separated from its word by the tag stripping.
    let text = text.replace(" ,", ",").replace(" .", ".").replace(" !", "!").replace(" ?", "?");
    (text, lang)
}

fn parse_segment(v: &Value) -> Segment {
    let mut seg = Segment {
        uris: Vec::new(),
        next: None,
        intro: HashMap::new(),
        outro: HashMap::new(),
        title: v["metadata"]["context_description"].as_str().unwrap_or("DJ").to_owned(),
        generic: false,
    };
    let mut segments = 0;
    let mut stock = 0;
    for page in v["pages"].as_array().into_iter().flatten() {
        for track in page["tracks"].as_array().into_iter().flatten() {
            let Some(uri) = track["uri"].as_str() else { continue };
            if !(uri.starts_with("spotify:track:") || uri.starts_with("spotify:episode:")) {
                continue;
            }
            seg.uris.push(uri.to_owned());
            if let Some(segment) = track["metadata"]["segment"].as_str() {
                segments += 1;
                if segment.starts_with("XX-") {
                    stock += 1;
                }
            }
            for (key, map) in [("narration.intro.ssml", &mut seg.intro), ("narration.outro.ssml", &mut seg.outro)] {
                if let Some(ssml) = track["metadata"][key].as_str() {
                    let (text, lang) = ssml_to_text(ssml);
                    if !text.is_empty() {
                        map.insert(uri.to_owned(), Narration { text, lang });
                    }
                }
            }
        }
        if let Some(next) = page["next_page_url"].as_str().filter(|s| !s.is_empty()) {
            seg.next = Some(spclient_path(next));
        }
    }
    seg.generic = segments > 0 && stock == segments;
    seg
}

/// The DJ session URL of a playlist, if the playlist is a DJ.
pub async fn lexicon_url(session: &Session, context: &str) -> Option<String> {
    if !context.starts_with("spotify:playlist:") {
        return None;
    }
    let ctx = session.spclient().get_context(context).await.ok()?;
    ctx.metadata.get("lexicon_context_url").map(|u| spclient_path(u))
}

pub async fn fetch(session: &Session, path: &str) -> Result<Segment, ApiError> {
    let bytes = session.spclient().request(&Method::GET, path, None, None).await?;
    let v: Value = serde_json::from_slice(&bytes).map_err(|e| ApiError::Network(e.to_string()))?;
    let seg = parse_segment(&v);
    info!("dj: segment of {} tracks, {} lines", seg.uris.len(), seg.intro.len() + seg.outro.len());
    if seg.uris.is_empty() {
        warn!("dj: the session answered with no tracks");
    }
    Ok(seg)
}

impl DjState {
    pub fn absorb(&mut self, seg: Segment) -> Vec<String> {
        self.generic = seg.generic;
        self.next = seg.next;
        self.intro.extend(seg.intro);
        self.outro.extend(seg.outro);
        let fresh: Vec<String> = seg.uris.into_iter().filter(|u| !self.uris.contains(u)).collect();
        self.uris.extend(fresh.iter().cloned());
        fresh
    }

    /// Whether `uri` is close enough to the end that the next segment is due.
    pub fn running_low(&self, uri: &str) -> bool {
        match self.uris.iter().position(|u| u == uri) {
            Some(i) => self.uris.len() - i <= 3,
            None => false,
        }
    }
}

pub type SharedDj = Mutex<Option<DjState>>;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ssml_becomes_speakable_text() {
        let (text, lang) = ssml_to_text(
            "<speak xml:lang=\"en-US\">Closing out with <entity type=\"artist\" uri=\"x\">Queen</entity>, obviously.</speak>",
        );
        assert_eq!(text, "Closing out with Queen, obviously.");
        assert_eq!(lang, "en-US");
    }

    #[test]
    fn stock_sessions_are_recognised() {
        let v: Value = serde_json::from_str(r#"{"pages":[{"tracks":[
            {"uri":"spotify:track:a","metadata":{"segment":"XX-Segment-74000"}},
            {"uri":"spotify:track:b","metadata":{"segment":"XX-Segment-81700"}}]}]}"#).unwrap();
        assert!(parse_segment(&v).generic);
        let v: Value = serde_json::from_str(r#"{"pages":[{"tracks":[
            {"uri":"spotify:track:a","metadata":{"segment":"US-Segment-1"}},
            {"uri":"spotify:track:b","metadata":{"segment":"XX-Segment-81700"}}]}]}"#).unwrap();
        assert!(!parse_segment(&v).generic);
    }

    #[test]
    fn hm_urls_become_spclient_paths() {
        assert_eq!(spclient_path("hm://lexicon-session-provider/x?y=1"), "/lexicon-session-provider/x?y=1");
    }

    #[test]
    fn segments_are_read() {
        let v: Value = serde_json::from_str(r#"{"metadata":{"context_description":"DJ"},"pages":[{"next_page_url":"hm://lexicon-session-provider/next","tracks":[
            {"uri":"spotify:track:a","metadata":{"narration.intro.ssml":"<speak xml:lang=\"en-US\">Hi</speak>"}},
            {"uri":"spotify:track:b","metadata":{}}]}]}"#).unwrap();
        let seg = parse_segment(&v);
        assert_eq!(seg.uris, ["spotify:track:a", "spotify:track:b"]);
        assert_eq!(seg.intro["spotify:track:a"].text, "Hi");
        assert_eq!(seg.next.as_deref(), Some("/lexicon-session-provider/next"));
        assert!(!seg.generic);
        let mut dj = DjState::default();
        assert_eq!(dj.absorb(seg).len(), 2);
        assert!(dj.running_low("spotify:track:b"));
    }
}
