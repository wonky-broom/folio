// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/folio.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace folio {

struct OdtOptions {
    std::string title;    // Optional override; defaults to ODT meta.xml dc:title or filename
    std::string author;   // Optional override; defaults to ODT meta.xml dc:creator
    std::string lang = "en";
    std::string created;  // Optional ISO-8601 UTC timestamp
};

// Convert an OpenDocument Text (.odt) archive into a self-contained,
// dual-layer, Folio v1.0 conformant Document (zero external dependencies).
Result<Document> import_odt_bytes(const uint8_t* data, size_t len, const OdtOptions& opts = {});
Result<Document> import_odt_file(const std::string& path, const OdtOptions& opts = {});

}  // namespace folio
