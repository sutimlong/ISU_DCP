#pragma once
#include <stdexcept>
#include <string>

namespace dcp {

// Thrown for inputs that can never produce a compliant DCP
// (e.g. a frame rate that does not divide 48 kHz evenly).
class Error : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

}  // namespace dcp
