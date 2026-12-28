#include "folio/folio_c.h"
#include "folio/folio.hpp"
#include "folio/markdown.hpp"

#include <cstdio>
#include <ctime>
#include <string>

namespace {

std::string now_utc_iso() {
    std::time_t t = std::time(nullptr);
    std::tm gmt{};
    gmtime_r(&t, &gmt);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &gmt);
    return std::string(buf);
}

void set_err(char* buf, size_t cap, const std::string& msg) {
    if (buf && cap > 0) {
        std::snprintf(buf, cap, "%s", msg.c_str());
    }
}

}  // namespace

extern "C" {

int folio_export_markdown_file(const char* markdown_utf8,
                               const char* title,
                               const char* author,
                               const char* out_path,
                               char* err_buf,
                               size_t err_cap) {
    if (!markdown_utf8 || !out_path || out_path[0] == '\0') {
        set_err(err_buf, err_cap, "Invalid markdown or output path");
        return 0;
    }
    folio::MarkdownOptions opts;
    if (title && title[0] != '\0') opts.title = title;
    if (author && author[0] != '\0') opts.author = author;
    opts.created = now_utc_iso();

    auto doc = folio::compile_markdown(markdown_utf8, opts);
    auto st = doc.save_file(out_path);
    if (!st) {
        set_err(err_buf, err_cap, st.error().code + ": " + st.error().message);
        return 0;
    }
    return 1;
}

int folio_validate_file_c(const char* path, char* err_buf, size_t err_cap) {
    if (!path || path[0] == '\0') {
        set_err(err_buf, err_cap, "Empty path");
        return 0;
    }
    auto rep = folio::Document::validate_file(path);
    if (rep.valid()) return 1;
    if (!rep.issues.empty()) {
        set_err(err_buf, err_cap, rep.issues[0].code + ": " + rep.issues[0].message);
    } else {
        set_err(err_buf, err_cap, "Validation failed");
    }
    return 0;
}

}  // extern "C"
