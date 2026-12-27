// Json.h -- forgiving accessors over Windows.Data.Json.
//
// The core's payloads use null freely (a missing cover, a track with no
// context), and Windows.Data.Json throws on every type mismatch. These return
// a default instead.
#pragma once

#include <string>

namespace spotify::json {

using winrt::Windows::Data::Json::JsonArray;
using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValue;
using winrt::Windows::Data::Json::JsonValueType;

inline bool Has(JsonObject const& o, wchar_t const* key, JsonValueType type) {
  if (!o || !o.HasKey(key)) return false;
  return o.GetNamedValue(key).ValueType() == type;
}

inline std::wstring Str(JsonObject const& o, wchar_t const* key,
                        std::wstring const& fallback = {}) {
  if (!Has(o, key, JsonValueType::String)) return fallback;
  return std::wstring(o.GetNamedString(key));
}

inline double Num(JsonObject const& o, wchar_t const* key, double fallback = 0) {
  if (!Has(o, key, JsonValueType::Number)) return fallback;
  return o.GetNamedNumber(key);
}

inline bool Bool(JsonObject const& o, wchar_t const* key, bool fallback = false) {
  if (!Has(o, key, JsonValueType::Boolean)) return fallback;
  return o.GetNamedBoolean(key);
}

inline JsonObject Obj(JsonObject const& o, wchar_t const* key) {
  if (!Has(o, key, JsonValueType::Object)) return nullptr;
  return o.GetNamedObject(key);
}

inline JsonArray Arr(JsonObject const& o, wchar_t const* key) {
  if (!Has(o, key, JsonValueType::Array)) return nullptr;
  return o.GetNamedArray(key);
}

inline JsonObject Parse(std::wstring const& text) {
  JsonObject out{nullptr};
  if (!JsonObject::TryParse(text, out)) return nullptr;
  return out;
}

// Builds {"key": "value", ...} safely for strings that come from anywhere.
inline JsonValue S(std::wstring const& s) { return JsonValue::CreateStringValue(s); }
inline JsonValue N(double d) { return JsonValue::CreateNumberValue(d); }
inline JsonValue B(bool b) { return JsonValue::CreateBooleanValue(b); }

}  // namespace spotify::json
