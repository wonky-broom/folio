// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace folio {

constexpr const char* kFolioVersion = "1.0";
constexpr const char* kMimeType = "application/vnd.folio+zip";
constexpr int kMaxJsonDepth = 64;
constexpr int kMaxGraphicsDepth = 64;
constexpr double kMaxPageDimensionMm = 5000.0;
constexpr double kMinVisibleAlpha = 0.05;
constexpr double kMinVisibleFontMm = 0.7;

struct Error {
    std::string code;
    std::string message;
};

template <typename T>
struct Result {
    std::variant<T, Error> data;

    bool ok() const { return std::holds_alternative<T>(data); }
    explicit operator bool() const { return ok(); }
    const T& value() const { return std::get<T>(data); }
    T& value() { return std::get<T>(data); }
    const Error& error() const { return std::get<Error>(data); }

    static Result<T> success(T val) { return Result<T>{std::move(val)}; }
    static Result<T> failure(std::string code, std::string msg) {
        return Result<T>{Error{std::move(code), std::move(msg)}};
    }
};

struct Status {
    std::optional<Error> err;
    bool ok() const { return !err.has_value(); }
    explicit operator bool() const { return ok(); }
    const Error& error() const { return *err; }

    static Status success() { return Status{std::nullopt}; }
    static Status failure(std::string code, std::string msg) {
        return Status{Error{std::move(code), std::move(msg)}};
    }
};

enum class FontEmbedMode {
    Subset = 0,    // Archival: only glyphs actually present in pages/*.fpg (smallest file)
    Editable = 1,  // Review/Forms: document glyphs + printable ASCII, Latin-1 & business punctuation
    Full = 2,      // Master/Advanced: complete untouched TrueType font bytes
};

struct FontDescriptor {
    std::string asset;
    std::string family;
    std::string style = "normal";
    int weight = 400;
};

struct PageDescriptor {
    std::string path;
    double width = 210.0;   // mm
    double height = 297.0;  // mm
    double bleed = 0.0;     // mm
    std::optional<double> scale;  // optional engineering scale ratio (e.g. 100 for 1:100)
    std::optional<std::array<double, 4>> trim;  // optional [x, y, width, height] in mm
};

struct Manifest {
    std::string folio = kFolioVersion;
    std::string id;
    std::string title;
    std::vector<std::string> authors;
    std::string lang = "en";
    std::string created;
    std::string origin = "native";      // native | scanned-ocr | generated
    std::string generator = "libfolio 1.0";
    std::string color_space = "srgb";   // srgb | display-p3 | cmyk
    std::optional<std::string> icc_profile;
    std::optional<std::string> description;
    std::vector<std::string> subject;
    std::optional<std::string> rights;
    std::optional<std::string> status;      // draft | review | approved | superseded
    std::optional<std::string> revision;    // e.g. "2.1"
    std::optional<std::string> supersedes;
    std::optional<std::string> font_embedding; // subset | editable | full
    std::vector<std::string> attachments;   // Binder / Portfolio child .folio paths
    std::map<std::string, FontDescriptor> fonts;
    std::vector<PageDescriptor> pages;
};

struct SemanticNode {
    std::string id;
    std::string type;
    std::optional<std::string> text;
    std::optional<std::string> alt;
    std::optional<std::string> latex;
    std::optional<bool> display;
    std::optional<std::string> href;
    std::optional<std::string> data_ref;
    std::optional<std::string> lang;
    std::optional<std::string> dir;
    std::optional<bool> ordered;
    std::optional<int> colspan;
    std::optional<int> rowspan;
    std::vector<SemanticNode> children;
};

struct NodeSpan {
    int page = 1;  // 1-indexed
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
};

struct SpatialIndex {
    std::string folio = kFolioVersion;
    std::map<std::string, std::vector<NodeSpan>> nodes;
};

struct ValidationIssue {
    enum class Severity { Error, Warning };
    Severity severity = Severity::Error;
    std::string code;
    std::string message;
};

struct ValidationReport {
    std::vector<ValidationIssue> issues;

    bool valid() const {
        for (const auto& i : issues) {
            if (i.severity == ValidationIssue::Severity::Error) return false;
        }
        return true;
    }

    void add_error(std::string code, std::string msg) {
        issues.push_back({ValidationIssue::Severity::Error, std::move(code), std::move(msg)});
    }
    void add_warning(std::string code, std::string msg) {
        issues.push_back({ValidationIssue::Severity::Warning, std::move(code), std::move(msg)});
    }
};

}  // namespace folio
