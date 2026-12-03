#include <nlohmann/json.hpp>

#include <sstream>

#include "dcp/verify/verifier.hpp"

namespace dcp::verify {

namespace {

std::string html_escape(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out += c;
    }
  }
  return out;
}

std::string rate_text(const Rational& r) {
  return r.den == 1 ? std::to_string(r.num) : std::to_string(r.num) + "/" + std::to_string(r.den);
}

}  // namespace

std::string to_json(const Report& r) {
  nlohmann::ordered_json j;
  j["dcp"] = r.dcp;
  j["tool"] = r.tool;
  j["checked_at"] = r.checked_at;
  j["summary"] = {{"errors", r.count(Level::Error)},
                  {"warnings", r.count(Level::Warning)},
                  {"infos", r.count(Level::Info)},
                  {"ok", r.ok()}};
  j["cpls"] = nlohmann::ordered_json::array();
  for (const auto& c : r.cpls) {
    j["cpls"].push_back({{"file", c.file},
                         {"id", c.id},
                         {"content_title", c.content_title},
                         {"kind", c.kind},
                         {"reels", c.reels},
                         {"duration", c.duration},
                         {"edit_rate", rate_text(c.edit_rate)},
                         {"width", c.width},
                         {"height", c.height},
                         {"signed", c.is_signed},
                         {"encrypted", c.encrypted}});
  }
  j["findings"] = nlohmann::ordered_json::array();
  for (const auto& f : r.findings) {
    j["findings"].push_back({{"rule", f.rule}, {"level", level_name(f.level)}, {"message", f.message}, {"location", f.location}});
  }
  // Replace invalid UTF-8 rather than throw: messages can quote file content.
  return j.dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace) + "\n";
}

std::string to_text(const Report& r) {
  std::ostringstream o;
  for (const auto& f : r.findings) {
    o << level_name(f.level) << " " << f.rule << ": " << f.message;
    if (!f.location.empty()) o << " [" << f.location << "]";
    o << "\n";
  }
  o << r.count(Level::Error) << " error(s), " << r.count(Level::Warning) << " warning(s), " << r.count(Level::Info)
    << " info\n";
  return o.str();
}

std::string to_html(const Report& r) {
  std::ostringstream o;
  const bool ok = r.ok();
  o << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
       "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
       "<title>DCP verification: " << html_escape(r.dcp) << "</title>\n<style>\n"
       ":root{color-scheme:light dark;--fg:#1d1d1f;--bg:#fff;--muted:#6e6e73;--line:#d2d2d7;--err:#c0392b;--warn:#b7791f;--info:#2b6cb0;--ok:#2f855a}\n"
       "@media (prefers-color-scheme:dark){:root{--fg:#f5f5f7;--bg:#1c1c1e;--muted:#a1a1a6;--line:#3a3a3c;--err:#ff6b5b;--warn:#f6c453;--info:#7cb7ff;--ok:#6fd49a}}\n"
       "body{font:15px/1.5 -apple-system,BlinkMacSystemFont,'Segoe UI',sans-serif;color:var(--fg);background:var(--bg);max-width:72rem;margin:2rem auto;padding:0 1rem}\n"
       "h1{font-size:1.4rem;margin:0 0 .25rem}h2{font-size:1.1rem;margin:2rem 0 .5rem}.muted{color:var(--muted)}\n"
       ".status{font-weight:600;font-size:1.1rem}.status.ok{color:var(--ok)}.status.bad{color:var(--err)}\n"
       "table{border-collapse:collapse;width:100%}th,td{text-align:left;padding:.4rem .6rem;border-bottom:1px solid var(--line);vertical-align:top}\n"
       "th{font-weight:600;color:var(--muted);font-size:.85rem}code{font:13px ui-monospace,Menlo,monospace}\n"
       ".error{color:var(--err);font-weight:600}.warning{color:var(--warn);font-weight:600}.info{color:var(--info)}\n"
       "</style>\n</head>\n<body>\n";
  o << "<h1>DCP verification</h1>\n<p class=\"muted\"><code>" << html_escape(r.dcp) << "</code> &middot; "
    << html_escape(r.tool) << " &middot; " << html_escape(r.checked_at) << "</p>\n";
  o << "<p class=\"status " << (ok ? "ok" : "bad") << "\">" << (ok ? "No errors" : "Errors found") << ": "
    << r.count(Level::Error) << " error(s), " << r.count(Level::Warning) << " warning(s), " << r.count(Level::Info)
    << " info</p>\n";

  o << "<h2>Compositions</h2>\n<table>\n<tr><th>Title</th><th>Kind</th><th>Reels</th><th>Duration</th><th>Rate</th>"
       "<th>Picture</th><th>Signed</th><th>Encrypted</th><th>File</th></tr>\n";
  for (const auto& c : r.cpls) {
    o << "<tr><td>" << html_escape(c.content_title) << "</td><td>" << html_escape(c.kind) << "</td><td>" << c.reels
      << "</td><td>" << c.duration << " frames</td><td>" << rate_text(c.edit_rate) << "</td><td>" << c.width << "&times;"
      << c.height << "</td><td>" << (c.is_signed ? "yes" : "no") << "</td><td>" << (c.encrypted ? "yes" : "no")
      << "</td><td><code>" << html_escape(c.file) << "</code></td></tr>\n";
  }
  o << "</table>\n";

  o << "<h2>Findings</h2>\n";
  if (r.findings.empty()) {
    o << "<p>None.</p>\n";
  } else {
    o << "<table>\n<tr><th>Level</th><th>Rule</th><th>Message</th><th>Location</th></tr>\n";
    for (const auto& f : r.findings) {
      o << "<tr><td class=\"" << level_name(f.level) << "\">" << level_name(f.level) << "</td><td><code>"
        << html_escape(f.rule) << "</code></td><td>" << html_escape(f.message) << "</td><td><code>"
        << html_escape(f.location) << "</code></td></tr>\n";
    }
    o << "</table>\n";
  }
  o << "</body>\n</html>\n";
  return o.str();
}

}  // namespace dcp::verify
