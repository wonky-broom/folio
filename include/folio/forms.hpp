// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/json.hpp"
#include "folio/types.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace folio {

struct FormField {
    std::string id;
    std::string type;  // text | number | date | checkbox | choice | signature_box
    int page = 1;
    std::array<double, 4> bbox{0, 0, 0, 0};  // mm
    bool required = false;
    std::optional<double> min_val;
    std::optional<double> max_val;
    std::optional<int> max_length;
    std::vector<std::string> options;
    std::optional<std::string> formula;  // pure non-Turing-complete expression
    std::optional<std::string> pattern;  // RFC 9485 I-Regexp (linear-time)
};

struct FormSchema {
    std::string folio = kFolioVersion;
    std::vector<FormField> fields;

    static Result<FormSchema> from_json(const JsonValue& j);
    JsonValue to_json() const;
};

// Pure, non-Turing-complete formula evaluator (Spec Section 10.1):
// Supports: +, -, *, /, parentheses, comparisons (<, <=, >, >=, ==, !=),
// field identifiers, SUM(...), ROUND(x, n), MIN(...), MAX(...), IF(cond, a, b).
Result<double> evaluate_formula(std::string_view expr,
                                const std::map<std::string, double>& values);

// Validates submitted form values against schema rules and recomputes calculated fields.
ValidationReport validate_form_values(const FormSchema& schema,
                                      const std::map<std::string, std::string>& text_values,
                                      std::map<std::string, double>* computed_out = nullptr);

}  // namespace folio
