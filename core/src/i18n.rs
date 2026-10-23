//! The core's own words, in the app's language.
//!
//! The screens the core builds carry a few words of their own ("Любимые
//! треки", "3 трека", "5 мин назад"...). They are written in Russian in the
//! code and looked up in the same per-language tables the shell uses
//! (app/SpotifyWP81/Strings/<code>.json, keyed by the Russian text), built into
//! the core here. A word missing from a table falls back to English, then to
//! the Russian itself. The language is the shell's choice, sent in the
//! settings -- the phone's display language unless the user picked another.

use std::collections::HashMap;
use std::sync::OnceLock;

use parking_lot::RwLock;

static LANGUAGE: RwLock<String> = RwLock::new(String::new());

const TABLES: &[(&str, &str)] = &[
    ("en", include_str!("../../app/SpotifyWP81/Strings/en.json")),
    ("uk", include_str!("../../app/SpotifyWP81/Strings/uk.json")),
    ("es", include_str!("../../app/SpotifyWP81/Strings/es.json")),
    ("pt", include_str!("../../app/SpotifyWP81/Strings/pt.json")),
    ("de", include_str!("../../app/SpotifyWP81/Strings/de.json")),
    ("fr", include_str!("../../app/SpotifyWP81/Strings/fr.json")),
    ("it", include_str!("../../app/SpotifyWP81/Strings/it.json")),
    ("pl", include_str!("../../app/SpotifyWP81/Strings/pl.json")),
    ("tr", include_str!("../../app/SpotifyWP81/Strings/tr.json")),
    ("zh", include_str!("../../app/SpotifyWP81/Strings/zh-Hans.json")),
    ("ja", include_str!("../../app/SpotifyWP81/Strings/ja.json")),
];

fn tables() -> &'static HashMap<&'static str, HashMap<String, String>> {
    static PARSED: OnceLock<HashMap<&'static str, HashMap<String, String>>> = OnceLock::new();
    PARSED.get_or_init(|| {
        TABLES
            .iter()
            .map(|(code, json)| (*code, serde_json::from_str(json).unwrap_or_default()))
            .collect()
    })
}

/// "ru", "en", "pt-BR", "zh-Hans"...: the table is chosen by the first part.
pub fn set_language(code: &str) {
    *LANGUAGE.write() = code.split(['-', '_']).next().unwrap_or("").to_ascii_lowercase();
}

fn language() -> String {
    let lang = LANGUAGE.read().clone();
    if lang.is_empty() { "ru".to_owned() } else { lang }
}

/// The text for `key` (its Russian original) in the app's language.
pub fn tr(key: &str) -> String {
    tr_in(&language(), key)
}

fn tr_in(lang: &str, key: &str) -> String {
    if lang == "ru" {
        return key.to_owned();
    }
    let t = tables();
    t.get(lang)
        .and_then(|m| m.get(key))
        .or_else(|| t.get("en").and_then(|m| m.get(key)))
        .cloned()
        .unwrap_or_else(|| key.to_owned())
}

/// `tr`, with {0}, {1}... filled in.
pub fn trf(key: &str, args: &[&str]) -> String {
    fill(tr(key), args)
}

fn fill(mut text: String, args: &[&str]) -> String {
    for (i, arg) in args.iter().enumerate() {
        text = text.replace(&format!("{{{i}}}"), arg);
    }
    text
}

/// A count with its noun: `one`, `few` and `many` are the Russian forms
/// ("{0} трек", "{0} трека", "{0} треков"); each language's table says what
/// they are there, and its own rule picks one.
pub fn plural(n: usize, one: &str, few: &str, many: &str) -> String {
    plural_in(&language(), n, one, few, many)
}

fn plural_in(lang: &str, n: usize, one: &str, few: &str, many: &str) -> String {
    let (m10, m100) = (n % 10, n % 100);
    let key = match lang {
        // East Slavic: 1, 21, 31... / 2-4, 22-24... / the rest.
        "ru" | "uk" => {
            if m10 == 1 && m100 != 11 {
                one
            } else if (2..=4).contains(&m10) && !(12..=14).contains(&m100) {
                few
            } else {
                many
            }
        }
        // Polish: only 1 itself is singular.
        "pl" => {
            if n == 1 {
                one
            } else if (2..=4).contains(&m10) && !(12..=14).contains(&m100) {
                few
            } else {
                many
            }
        }
        // Chinese and Japanese: no plural.
        "zh" | "ja" => many,
        // French: 0 and 1 are singular.
        "fr" => {
            if n <= 1 {
                one
            } else {
                many
            }
        }
        _ => {
            if n == 1 {
                one
            } else {
                many
            }
        }
    };
    fill(tr_in(lang, key), &[&n.to_string()])
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_table_parses_and_plurals_follow_the_language() {
        for (code, json) in TABLES {
            let parsed: Result<HashMap<String, String>, _> = serde_json::from_str(json);
            assert!(parsed.is_ok(), "{code}.json does not parse");
        }
        let forms = ("{0} трек", "{0} трека", "{0} треков");
        assert_eq!(plural_in("ru", 21, forms.0, forms.1, forms.2), "21 трек");
        assert_eq!(plural_in("ru", 12, forms.0, forms.1, forms.2), "12 треков");
        assert_eq!(plural_in("en", 1, forms.0, forms.1, forms.2), "1 track");
        assert_eq!(plural_in("en", 3, forms.0, forms.1, forms.2), "3 tracks");
        assert_eq!(plural_in("pl", 22, forms.0, forms.1, forms.2), "22 utwory");
        assert_eq!(tr_in("en", "Любимые треки"), "Liked Songs");
        assert_eq!(tr_in("de", "Любимые треки"), "Lieblingssongs");
    }
}
