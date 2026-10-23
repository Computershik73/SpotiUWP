#include "pch.h"
#include "I18n.h"

#include <unordered_map>

#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.System.UserProfile.h>

#include "Log.h"

namespace spotify {
namespace i18n {
namespace {

std::wstring gCurrent = L"ru";
std::unordered_map<std::wstring, std::wstring> gTable;     // the chosen language
std::unordered_map<std::wstring, std::wstring> gEnglish;   // what is missing there

// The file a language's table is in.
std::wstring FileOf(std::wstring const& code) {
  if (code == L"pt-BR") return L"pt";
  return code;
}

std::unordered_map<std::wstring, std::wstring> Load(std::wstring const& code) {
  std::unordered_map<std::wstring, std::wstring> table;
  if (code == L"ru") return table;
  try {
    std::wstring path(winrt::Windows::ApplicationModel::Package::Current().InstalledLocation().Path());
    path += L"\\Strings\\" + FileOf(code) + L".json";
    CREATEFILE2_EXTENDED_PARAMETERS params{};
    params.dwSize = sizeof(params);
    params.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
    HANDLE h = ::CreateFile2(path.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, &params);
    if (h == INVALID_HANDLE_VALUE) {
      Log::Write(L"i18n: no table for " + code);
      return table;
    }
    std::string bytes;
    char buf[16384];
    DWORD read = 0;
    while (::ReadFile(h, buf, sizeof(buf), &read, nullptr) && read > 0) bytes.append(buf, read);
    ::CloseHandle(h);
    auto obj = winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(bytes));
    for (auto const& kv : obj) {
      table.emplace(std::wstring(kv.Key()), std::wstring(kv.Value().GetString()));
    }
  } catch (winrt::hresult_error const& e) {
    Log::Write(L"i18n: the table for " + code + L" could not be read", std::wstring(e.message()));
  }
  return table;
}

// The app's language for a BCP-47 tag.
std::wstring Resolve(std::wstring tag) {
  for (auto& c : tag) c = static_cast<wchar_t>(towlower(c));
  const std::wstring primary = tag.substr(0, tag.find(L'-'));
  if (primary == L"pt") return L"pt-BR";
  if (primary == L"zh") return L"zh-Hans";
  for (auto const& l : Languages()) {
    std::wstring code = l.code;
    for (auto& c : code) c = static_cast<wchar_t>(towlower(c));
    if (code == primary) return l.code;
  }
  // Where Russian is the language people read besides their own.
  for (auto const* cis : {L"be", L"kk", L"ky", L"tg", L"uz", L"hy", L"az", L"tk", L"mn"}) {
    if (primary == cis) return L"ru";
  }
  return L"en";
}

}  // namespace

std::vector<Language> const& Languages() {
  static const std::vector<Language> all = {
      {L"ru", L"Русский"},        {L"en", L"English"},
      {L"uk", L"Українська"},     {L"es", L"Español"},
      {L"pt-BR", L"Português (Brasil)"}, {L"de", L"Deutsch"},
      {L"fr", L"Français"},       {L"it", L"Italiano"},
      {L"pl", L"Polski"},         {L"tr", L"Türkçe"},
      {L"zh-Hans", L"中文（简体）"}, {L"ja", L"日本語"},
  };
  return all;
}

std::wstring SystemLanguage() {
  try {
    // The display languages the user put in order, not the region.
    auto langs = winrt::Windows::System::UserProfile::GlobalizationPreferences::Languages();
    if (langs.Size() > 0) return Resolve(std::wstring(langs.GetAt(0)));
  } catch (winrt::hresult_error const&) {
  }
  return L"en";
}

void Init(std::wstring const& chosen) {
  gCurrent = chosen.empty() ? SystemLanguage() : Resolve(chosen);
  gTable = Load(gCurrent);
  gEnglish = gCurrent == L"en" || gCurrent == L"ru" ? decltype(gEnglish){} : Load(L"en");
  // The system's own controls (a toggle's "On"/"Off", pickers) in the same
  // language.
  try {
    winrt::Windows::Globalization::ApplicationLanguages::PrimaryLanguageOverride(
        gCurrent == L"pt-BR" ? L"pt-BR" : gCurrent);
  } catch (winrt::hresult_error const&) {
  }
  Log::Write(L"i18n: language " + gCurrent + (chosen.empty() ? L" (the phone's)" : L" (chosen)"));
}

std::wstring const& Current() { return gCurrent; }

std::wstring ServerLanguage() {
  if (gCurrent == L"zh-Hans") return L"zh-CN";
  return gCurrent;
}

}  // namespace i18n

std::wstring T(std::wstring_view ru) {
  const std::wstring key(ru);
  if (i18n::Current() == L"ru") return key;
  if (auto it = i18n::gTable.find(key); it != i18n::gTable.end()) return it->second;
  if (auto it = i18n::gEnglish.find(key); it != i18n::gEnglish.end()) return it->second;
  return key;
}

std::wstring F(std::wstring_view ru, std::initializer_list<std::wstring_view> args) {
  std::wstring text = T(ru);
  size_t i = 0;
  for (auto const& arg : args) {
    const std::wstring mark = L"{" + std::to_wstring(i++) + L"}";
    for (size_t at = text.find(mark); at != std::wstring::npos; at = text.find(mark, at + arg.size())) {
      text.replace(at, mark.size(), arg);
    }
  }
  return text;
}

}  // namespace spotify
