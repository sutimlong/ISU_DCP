#pragma once
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace dcp {

// One result of a compliance check. rule ids are stable strings
// (e.g. "J2K-GUARD-BITS") shared by checkers, tests and reports.
enum class Level { Error, Warning, Info };

struct Finding {
  Finding() = default;
  Finding(std::string r, Level l, std::string m, std::string loc = {})
      : rule(std::move(r)), level(l), message(std::move(m)), location(std::move(loc)) {}

  std::string rule;
  Level level = Level::Error;
  std::string message;
  std::string location;  // file (relative to the DCP), optionally with a reel/frame; empty if global
};

inline const char* level_name(Level l) {
  switch (l) {
    case Level::Error: return "error";
    case Level::Warning: return "warning";
    case Level::Info: return "info";
  }
  return "error";
}

inline bool has_errors(const std::vector<Finding>& f) {
  return std::any_of(f.begin(), f.end(), [](const Finding& x) { return x.level == Level::Error; });
}

inline bool has_rule(const std::vector<Finding>& f, const std::string& rule) {
  return std::any_of(f.begin(), f.end(), [&](const Finding& x) { return x.rule == rule; });
}

}  // namespace dcp
