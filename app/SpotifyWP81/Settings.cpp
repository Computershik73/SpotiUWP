#include "pch.h"
#include "Settings.h"

#include "Json.h"

#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Security.ExchangeActiveSyncProvisioning.h>

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Storage;

namespace spotify {
namespace {

template <typename T>
T Read(ApplicationDataContainer const& c, wchar_t const* key, T fallback) {
  auto v = c.Values().TryLookup(key);
  if (!v) return fallback;
  return unbox_value_or<T>(v, fallback);
}

std::wstring DefaultDeviceName() {
  // The model name ("Lumia 950") is what someone picking a speaker in
  // another Spotify app recognises.
  try {
    winrt::Windows::Security::ExchangeActiveSyncProvisioning::EasClientDeviceInformation info;
    std::wstring model(info.SystemProductName());
    if (!model.empty()) return model;
  } catch (...) {
  }
  return L"Windows Phone";
}

}  // namespace

Settings Settings::Load() {
  Settings s;
  auto c = ApplicationData::Current().LocalSettings();
  s.deviceName = std::wstring(Read<hstring>(c, L"deviceName", hstring(DefaultDeviceName())));
  s.bitrate = Read<int32_t>(c, L"bitrate", 160);
  s.normalisation = Read<bool>(c, L"normalisation", true);
  s.gapless = Read<bool>(c, L"gapless", true);
  s.cacheMb = Read<int32_t>(c, L"cacheMb", 256);
  s.verboseLog = Read<bool>(c, L"verboseLog", false);
#ifdef SPOTIFY_DESKTOP_PREVIEW
  // On a PC the system's proxy may be a local one (127.0.0.1), which an app
  // container cannot reach; the desktop preview goes direct unless told
  // otherwise.
  s.proxy = std::wstring(Read<hstring>(c, L"proxy", hstring(L"direct")));
#else
  s.proxy = std::wstring(Read<hstring>(c, L"proxy", hstring()));
#endif
  s.djVoice = Read<bool>(c, L"djVoice", true);
  s.offline = Read<bool>(c, L"offline", false);
  s.language = std::wstring(Read<hstring>(c, L"language", hstring()));
  return s;
}

void Settings::Save() const {
  auto v = ApplicationData::Current().LocalSettings().Values();
  v.Insert(L"deviceName", box_value(hstring(deviceName)));
  v.Insert(L"bitrate", box_value(int32_t(bitrate)));
  v.Insert(L"normalisation", box_value(normalisation));
  v.Insert(L"gapless", box_value(gapless));
  v.Insert(L"cacheMb", box_value(int32_t(cacheMb)));
  v.Insert(L"verboseLog", box_value(verboseLog));
  v.Insert(L"proxy", box_value(hstring(proxy)));
  v.Insert(L"djVoice", box_value(djVoice));
  v.Insert(L"offline", box_value(offline));
  v.Insert(L"language", box_value(hstring(language)));
}

std::wstring Settings::ToJson() const {
  using namespace json;
  JsonObject o;
  o.Insert(L"device_name", S(deviceName));
  o.Insert(L"bitrate", N(bitrate));
  o.Insert(L"normalisation", B(normalisation));
  o.Insert(L"gapless", B(gapless));
  o.Insert(L"cache_mb", N(cacheMb));
  // The core's own words, and what Spotify's servers write, in the app's language.
  o.Insert(L"language", S(i18n::ServerLanguage()));
  o.Insert(L"verbose_log", B(verboseLog));
  o.Insert(L"proxy", S(proxy));
  o.Insert(L"offline", B(offline));
  // The home feed is arranged for the listener's time of day.
  try {
    o.Insert(L"time_zone", S(std::wstring(winrt::Windows::Globalization::Calendar().GetTimeZone())));
  } catch (...) {
  }
  return std::wstring(o.Stringify());
}

}  // namespace spotify
