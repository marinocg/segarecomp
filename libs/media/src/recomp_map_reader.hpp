#pragma once

// Internal to libs/media: the field readers and limits every recompilation map shares (schema 1 of `segarecomp-recompilation-map`).
//
// RECOMP-MAP-SHARED(#337): this is the ONE home of these helpers. libs/media/src/recomp_map.cpp (Saturn, ADR 0376 of that branch) was written with private copies of
// Failure/fail, member, closed, text, hex (both), digest, id_token, the provenance block and the JSON limits: on rebase delete those copies and use these.

#include "patch_archive.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

namespace segarecomp::recomp_map_reader {

using patch::detail::Value;
using Kind = Value::Kind;

inline constexpr const char *kFormat = "segarecomp-recompilation-map";
inline constexpr std::size_t kMaxMapBytes = std::size_t{16} << 20U;
inline constexpr std::size_t kMaxRoots = std::size_t{1} << 17U;

struct Failure {
  std::string text;
};

[[noreturn]] inline void fail(std::string text) { throw Failure{std::move(text)}; }

inline const Value &member(const Value &object, const char *key, Kind kind) {
  const Value *v = object.find(key);
  if (v == nullptr) fail(std::string("missing \"") + key + "\"");
  if (v->kind != kind) fail(std::string("\"") + key + "\" has the wrong type");
  return *v;
}

inline void closed(const Value &object, std::initializer_list<const char *> keys, const char *what) {
  if (object.kind != Kind::object) fail(std::string(what) + " is not an object");
  for (const std::string &key : object.keys)
    if (std::none_of(keys.begin(), keys.end(), [&](const char *k) { return key == k; })) fail(std::string(what) + " has an unknown member \"" + key + "\"");
}

inline const std::string &text(const Value &object, const char *key) { return member(object, key, Kind::string).text; }

// Canonical lowercase hexadecimal: "0x0" or "0x" followed by up to eight digits without a leading zero.
inline std::uint32_t hex(const Value &v, const char *what) {
  if (v.kind != Kind::string) fail(std::string(what) + " is not a hexadecimal string");
  const std::string &s = v.text;
  bool ok = s.size() >= 3 && s.size() <= 10 && s[0] == '0' && s[1] == 'x' && (s.size() == 3 || s[2] != '0');
  std::uint32_t value = 0;
  for (std::size_t i = 2; ok && i < s.size(); ++i) {
    const char c = s[i];
    if (c >= '0' && c <= '9') value = value << 4U | static_cast<std::uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f') value = value << 4U | static_cast<std::uint32_t>(c - 'a' + 10);
    else ok = false;
  }
  if (!ok) fail(std::string(what) + " is not canonical hexadecimal (\"0x\", lowercase, no leading zero)");
  return value;
}

inline std::uint32_t hex(const Value &object, const char *key, const char *what) {
  const Value *v = object.find(key);
  if (v == nullptr) fail(std::string(what) + " has no \"" + key + "\"");
  return hex(*v, what);
}

inline std::string digest(const Value &object, const char *key) {
  const std::string &s = text(object, key);
  if (!patch::detail::is_hex64(s)) fail(std::string("\"") + key + "\" is not a lowercase SHA-256");
  return s;
}

inline bool id_token(const std::string &s) {
  if (s.empty() || s.size() > 32) return false;
  return std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; });
}

struct Provenance {
  std::string tool, tool_version, evidence;
  bool human_reviewed = false;
};

inline Provenance provenance(const Value &document) {
  const Value &p = member(document, "provenance", Kind::object);
  closed(p, {"tool", "tool_version", "human_reviewed", "evidence"}, "\"provenance\"");
  Provenance out{text(p, "tool"), text(p, "tool_version"), text(p, "evidence"), member(p, "human_reviewed", Kind::boolean).flag};
  if (!patch::detail::token(out.tool, 64, true) || !patch::detail::token(out.tool_version, 64, true)) fail("\"provenance\" names an invalid tool");
  if (out.evidence != "static-proven" && out.evidence != "runtime-observed" && out.evidence != "decompiler-proposed" && out.evidence != "mixed") fail("unknown evidence class");
  return out;
}

// The document as JSON under the limits of schema 1, with its format and schema checked. Throws Failure.
inline Value document(std::string_view source) {
  if (source.size() > kMaxMapBytes) fail("the map is larger than 16 MiB");
  patch::detail::JsonLimits limits;
  limits.max_items = kMaxRoots;
  limits.max_members = 16;
  limits.max_string = 255;
  limits.max_depth = 8;
  limits.allow_booleans = true;
  Value doc;
  std::string error;
  if (!patch::detail::parse_json(source, limits, doc, error)) fail(error.empty() ? "the map is not valid JSON within its limits" : error);
  if (doc.kind != Kind::object || text(doc, "format") != kFormat) fail("not a recompilation map");
  if (member(doc, "schema", Kind::number).number != 1) fail("unsupported schema (this product reads schema 1)");
  return doc;
}

}  // namespace segarecomp::recomp_map_reader
