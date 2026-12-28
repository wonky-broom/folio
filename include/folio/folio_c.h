#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Compile UTF-8 Markdown into a valid, self-contained Folio v1.0 archive (.folio).
// Returns 1 on success, 0 on error (writing a NUL-terminated error message to err_buf if provided).
int folio_export_markdown_file(const char* markdown_utf8,
                               const char* title,
                               const char* author,
                               const char* out_path,
                               char* err_buf,
                               size_t err_cap);

// Validate an existing .folio file against Folio v1.0 rules.
// Returns 1 if valid, 0 if invalid.
int folio_validate_file_c(const char* path, char* err_buf, size_t err_cap);

#ifdef __cplusplus
}
#endif
