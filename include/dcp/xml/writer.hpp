#pragma once
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Minimal indented XML writer for the packaging documents. Text and
// attribute values are escaped; anything that is not valid UTF-8 or not an
// XML 1.0 character throws dcp::Error.

namespace dcp::xml {

class Writer {
 public:
  using Attributes = std::vector<std::pair<std::string, std::string>>;

  Writer();  // writes the <?xml ...?> declaration

  void open(std::string_view name, const Attributes& attrs = {});
  void close();                                            // closes the innermost open element
  void leaf(std::string_view name, std::string_view text, const Attributes& attrs = {});
  void empty(std::string_view name, const Attributes& attrs = {});

  // Returns the document; all elements must be closed.
  std::string str() const;

 private:
  void indent();
  void start_tag(std::string_view name, const Attributes& attrs);
  std::string out_;
  std::vector<std::string> stack_;
};

std::string escape(std::string_view s, bool attribute);

}  // namespace dcp::xml
