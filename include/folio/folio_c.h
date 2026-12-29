// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FolioBuilder FolioBuilder;

// High-level Markdown -> .folio helper
int folio_export_markdown_file(const char* markdown_utf8,
                               const char* title,
                               const char* author,
                               const char* out_path,
                               char* err_buf,
                               size_t err_cap);

// Validate an existing .folio file against Folio v1.0 rules (returns 1 if valid, 0 if invalid)
int folio_validate_file_c(const char* path, char* err_buf, size_t err_cap);

// Low-level Document Builder C API (for apps with their own layout engines like TextEdit/Sheet/Canvas)
FolioBuilder* folio_builder_new(const char* title,
                                const char* author,
                                const char* lang,
                                const char* generator);
void folio_builder_free(FolioBuilder* b);

void folio_builder_add_font_bytes(FolioBuilder* b,
                                  const char* font_id,
                                  const char* family,
                                  const char* style,
                                  int weight,
                                  const void* ttf_bytes,
                                  size_t ttf_len);

// Embed a PNG or JPEG file from disk into assets/sha256/<hex>.<ext>; returns 1 on success
int folio_builder_add_image_file(FolioBuilder* b,
                                 const char* file_path,
                                 char* out_asset_path,
                                 size_t out_cap);

void folio_builder_add_data(FolioBuilder* b,
                            const char* data_path,
                            const void* bytes,
                            size_t len);

// Optional document lifecycle metadata (status: draft|review|approved|superseded)
void folio_builder_set_lifecycle(FolioBuilder* b,
                                 const char* status,
                                 const char* revision,
                                 const char* supersedes);

// Font embedding mode on save:
//   0 = Subset (archival, only glyphs used on pages — smallest)
//   1 = Editable (document glyphs + printable ASCII/Latin-1 & punctuation — forms/review)
//   2 = Full (complete untouched TrueType font bytes — advanced/master)
#define FOLIO_FONT_EMBED_SUBSET   0
#define FOLIO_FONT_EMBED_EDITABLE 1
#define FOLIO_FONT_EMBED_FULL     2
void folio_builder_set_font_embed_mode(FolioBuilder* b, int mode);

// Open a .folio archive and extract either embedded data/source.md (*out_from_source=1)
// or semantic.json Markdown (*out_from_source=0). Caller must free(*out_utf8).
// Returns 1 on success, 0 on error.
int folio_extract_source_or_markdown(const char* folio_path,
                                     char** out_utf8,
                                     size_t* out_len,
                                     int* out_from_source,
                                     char* err_buf,
                                     size_t err_cap);

// Returns 0-indexed page index
int folio_builder_add_page(FolioBuilder* b, double width_mm, double height_mm);

void folio_builder_add_node(FolioBuilder* b,
                            const char* id,
                            const char* type,
                            const char* text,
                            const char* alt);

void folio_builder_add_math_node(FolioBuilder* b,
                                 const char* id,
                                 const char* latex,
                                 int display,
                                 const char* alt);

// Typeset a LaTeX math expression into vector + glyph opcodes bound to node_id.
// Returns the laid-out width in mm.
double folio_page_math(FolioBuilder* b, int page_idx,
                       const char* node_id, const char* font_id,
                       double size_mm, double x, double baseline_y,
                       double r, double g, double bl, double a,
                       const char* latex, int display);

// Measure exact UTF-8 text width in mm using an embedded font in the builder.
double folio_measure_text_mm(FolioBuilder* b, const char* font_id,
                             double size_mm, const char* utf8_text);

void folio_builder_add_index(FolioBuilder* b,
                             const char* node_id,
                             int page_1idx,
                             double x_mm, double y_mm, double w_mm, double h_mm);

void folio_page_artifact(FolioBuilder* b, int page_idx, const char* role);
void folio_page_node(FolioBuilder* b, int page_idx, const char* node_id);
void folio_page_layer(FolioBuilder* b, int page_idx, const char* layer_name);
void folio_page_set_scale(FolioBuilder* b, int page_idx, double scale);
void folio_page_fill_rect(FolioBuilder* b, int page_idx,
                          double x, double y, double w, double h,
                          double r, double g, double bl, double a);
void folio_page_stroke_rect(FolioBuilder* b, int page_idx,
                            double x, double y, double w, double h,
                            double lw, double r, double g, double bl, double a);
void folio_page_line(FolioBuilder* b, int page_idx,
                     double x1, double y1, double x2, double y2,
                     double lw, double r, double g, double bl, double a);
void folio_page_circle(FolioBuilder* b, int page_idx,
                       double cx, double cy, double radius,
                       int filled, double lw,
                       double r, double g, double bl, double a);
void folio_page_text(FolioBuilder* b, int page_idx,
                     const char* font_id, double size_mm,
                     double x, double y,
                     double r, double g, double bl, double a,
                     const char* utf8_text);
void folio_page_image(FolioBuilder* b, int page_idx,
                      const char* asset_path,
                      double x, double y, double w, double h);

int folio_builder_save(FolioBuilder* b, const char* out_path, char* err_buf, size_t err_cap);

#ifdef __cplusplus
}
#endif
