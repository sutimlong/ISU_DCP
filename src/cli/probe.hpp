#pragma once
#include <filesystem>
#include <optional>

#include <nlohmann/json.hpp>

// `dcpmaker probe`: what a source file holds, as JSON, for front ends (the
// macOS app) and for people checking a file before adding it.
//
//   movie / audio file -> {"kind": "media", "video": {...} | null, "audio": {...} | null}
//   .srt              -> {"kind": "subtitle", "subtitle": {cues, first_ms, last_ms, ...}}
//   .ttf / .otf       -> {"kind": "font", "font": {family, glyphs}}
//
// With a font, a subtitle probe also lists the characters the font lacks.

namespace dcpmaker {

nlohmann::ordered_json probe_file(const std::filesystem::path& file,
                                  const std::optional<std::filesystem::path>& font = std::nullopt);

}  // namespace dcpmaker
