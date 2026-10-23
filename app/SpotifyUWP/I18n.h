// I18n.h -- the app's language.
//
// Every string the app shows is written in Russian in the code and looked up
// by that text in Strings/<code>.json (packaged beside the executable; the
// Rust core builds the same tables in, core/src/i18n.rs). A string missing
// from a table falls back to English, then to the Russian original.
//
// The language is the phone's display language -- the first of the user's
// preferred languages, not the region or the Spotify account's country --
// unless one is chosen in Settings; a language the app does not have falls
// back to English (Russian for the CIS languages).
#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace spotify {

namespace i18n {

struct Language {
  const wchar_t* code;  // "ru", "en", "pt-BR", "zh-Hans"...
  const wchar_t* name;  // in itself: "Русский", "English", "Deutsch"...
};

// The languages the app is translated into.
std::vector<Language> const& Languages();

// Loads the table for `chosen` ("" = the phone's language). Once, before any
// page is built.
void Init(std::wstring const& chosen);

// The language in use, and the one the phone would give.
std::wstring const& Current();
std::wstring SystemLanguage();

// For the core and the servers: "ru", "en", "pt-BR", "zh-CN"...
std::wstring ServerLanguage();

}  // namespace i18n

// The text for `ru` in the app's language.
std::wstring T(std::wstring_view ru);

// T, with {0}, {1}... replaced by `args`.
std::wstring F(std::wstring_view ru, std::initializer_list<std::wstring_view> args);

}  // namespace spotify
