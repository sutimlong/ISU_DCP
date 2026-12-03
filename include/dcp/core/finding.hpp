#pragma once
#include <algorithm>
#include <string>
#include <vector>

namespace dcp {

// One result of a compliance check. rule ids are stable strings
// (e.g. "J2K-GUARD-BITS") shared by checkers, tests and reports.
enum class Level { Error, Warning, Info };

struct Finding {
  std::string rule;
  Level level = Level::Error;
  std::string message;
};

inline bool has_errors(const std::vector<Finding>& f) {
  return std::any_of(f.begin(), f.end(), [](const Finding& x) { return x.level == Level::Error; });
}

inline bool has_rule(const std::vector<Finding>& f, const std::string& rule) {
  return std::any_of(f.begin(), f.end(), [&](const Finding& x) { return x.rule == rule; });
}

}  // namespace dcp
