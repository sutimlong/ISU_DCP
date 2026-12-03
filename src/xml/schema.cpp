#include "dcp/xml/schema.hpp"

#include <libxml/parser.h>
#include <libxml/parserInternals.h>
#include <libxml/xmlschemas.h>

#include <filesystem>
#include <memory>
#include <string_view>

#include "dcp/core/error.hpp"

namespace dcp::xml {

namespace {

struct Collector {
  std::vector<Finding>* out;
  const char* rule;
};

void structured_error(void* ctx, const xmlError* err) {
  auto* c = static_cast<Collector*>(ctx);
  std::string msg = err && err->message ? err->message : "unknown error";
  while (!msg.empty() && (msg.back() == '\n' || msg.back() == ' ')) msg.pop_back();
  c->out->push_back({c->rule, Level::Error, "line " + std::to_string(err ? err->line : 0) + ": " + msg});
}

// libxml2 2.12 made the callback's error parameter const.
#if LIBXML_VERSION >= 21200
void callback(void* ctx, const xmlError* err) { structured_error(ctx, err); }
#else
void callback(void* ctx, xmlError* err) { structured_error(ctx, err); }
#endif

// Schemas import each other by http URL (the CPL and PKL schemas import
// xmldsig and xml.xsd from w3.org). While a schema is loaded, such a URL is
// answered from the schema's own folder by file name, and never from the
// network: a missing local copy is a load error.
std::filesystem::path g_schema_dir;
xmlExternalEntityLoader g_previous_loader = nullptr;

xmlParserInputPtr local_loader(const char* url, const char* id, xmlParserCtxtPtr ctxt) {
  if (url) {
    const std::string_view u(url);
    if (u.rfind("http://", 0) == 0 || u.rfind("https://", 0) == 0) {
      const std::filesystem::path local = g_schema_dir / std::string(u.substr(u.rfind('/') + 1));
      if (std::filesystem::is_regular_file(local)) return xmlNewInputFromFile(ctxt, local.string().c_str());
      return nullptr;
    }
  }
  return g_previous_loader(url, id, ctxt);
}

struct ScopedLocalLoader {
  explicit ScopedLocalLoader(const std::string& xsd_path) {
    g_schema_dir = std::filesystem::path(xsd_path).parent_path();
    g_previous_loader = xmlGetExternalEntityLoader();
    xmlSetExternalEntityLoader(local_loader);
  }
  ~ScopedLocalLoader() { xmlSetExternalEntityLoader(g_previous_loader); }
  ScopedLocalLoader(const ScopedLocalLoader&) = delete;
  ScopedLocalLoader& operator=(const ScopedLocalLoader&) = delete;
};

}  // namespace

std::vector<Finding> validate_against_xsd(const std::string& document, const std::string& xsd_path) {
  std::vector<Finding> out;
  std::vector<Finding> schema_errors;
  Collector schema_collector{&schema_errors, "XML-SCHEMA"};

  const ScopedLocalLoader loader(xsd_path);
  std::unique_ptr<xmlSchemaParserCtxt, decltype(&xmlSchemaFreeParserCtxt)> pctx(
      xmlSchemaNewParserCtxt(xsd_path.c_str()), xmlSchemaFreeParserCtxt);
  if (!pctx) throw Error("xml: cannot create schema parser for " + xsd_path);
  xmlSchemaSetParserStructuredErrors(pctx.get(), callback, &schema_collector);
  std::unique_ptr<xmlSchema, decltype(&xmlSchemaFree)> schema(xmlSchemaParse(pctx.get()), xmlSchemaFree);
  if (!schema) {
    std::string msg = "xml: cannot load schema " + xsd_path;
    if (!schema_errors.empty()) msg += ": " + schema_errors.front().message;
    throw Error(msg);
  }

  Collector parse_collector{&out, "XML-PARSE"};
  std::unique_ptr<xmlParserCtxt, decltype(&xmlFreeParserCtxt)> parser(xmlNewParserCtxt(), xmlFreeParserCtxt);
  if (!parser) throw Error("xml: cannot create parser");
  xmlSetStructuredErrorFunc(&parse_collector, callback);
  std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
      xmlCtxtReadMemory(parser.get(), document.data(), static_cast<int>(document.size()), "document.xml", nullptr,
                        XML_PARSE_NONET),
      xmlFreeDoc);
  xmlSetStructuredErrorFunc(nullptr, nullptr);
  if (!doc) {
    if (out.empty()) out.push_back({"XML-PARSE", Level::Error, "document is not well-formed XML"});
    return out;
  }

  Collector valid_collector{&out, "XML-SCHEMA"};
  std::unique_ptr<xmlSchemaValidCtxt, decltype(&xmlSchemaFreeValidCtxt)> vctx(xmlSchemaNewValidCtxt(schema.get()),
                                                                               xmlSchemaFreeValidCtxt);
  if (!vctx) throw Error("xml: cannot create validation context");
  xmlSchemaSetValidStructuredErrors(vctx.get(), callback, &valid_collector);
  const int rc = xmlSchemaValidateDoc(vctx.get(), doc.get());
  if (rc != 0 && out.empty()) out.push_back({"XML-SCHEMA", Level::Error, "document does not match the schema"});
  return out;
}

}  // namespace dcp::xml
