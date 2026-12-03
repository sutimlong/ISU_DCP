#pragma once
#include <string>
#include <vector>

#include "dcp/core/finding.hpp"

// XML Schema validation with libxml2 (MIT). Used by the tests now and by the
// verifier later (CPL, PKL, ASSETMAP, ST 428-7).
//
// The SMPTE schemas are not shipped in this repository: tools/fetch_schemas.py
// downloads pinned copies (checked by SHA-256) into schemas/.

namespace dcp::xml {

// Rule ids: XML-PARSE (document not well-formed), XML-SCHEMA (schema
// violation; one finding per libxml2 error, with the line number).
// Throws dcp::Error if the schema file itself cannot be loaded.
std::vector<Finding> validate_against_xsd(const std::string& document, const std::string& xsd_path);

}  // namespace dcp::xml
