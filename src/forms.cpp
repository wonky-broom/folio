// SPDX-License-Identifier: Apache-2.0
#include "folio/forms.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <set>

namespace folio {

namespace {

bool is_valid_field_type(std::string_view t) {
    return t == "text" || t == "number" || t == "date" ||
           t == "checkbox" || t == "choice" || t == "signature_box";
}

bool is_valid_iso_date(std::string_view s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    for (size_t i : {0, 1, 2, 3, 5, 6, 8, 9}) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    int m = std::stoi(std::string(s.substr(5, 2)));
    int d = std::stoi(std::string(s.substr(8, 2)));
    return m >= 1 && m <= 12 && d >= 1 && d <= 31;
}

class FormulaParser {
public:
    FormulaParser(std::string_view src, const std::map<std::string, double>& vals)
        : src_(src), vals_(vals) {}

    Result<double> parse() {
        auto v = parse_comparison(0);
        if (!v) return v;
        skip_ws();
        if (pos_ != src_.size()) {
            return Result<double>::failure("FORMULA_SYNTAX", "Unexpected trailing tokens in formula");
        }
        return v;
    }

private:
    static constexpr int kMaxDepth = 32;

    void skip_ws() {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) ++pos_;
    }

    bool match(std::string_view tok) {
        skip_ws();
        if (src_.substr(pos_, tok.size()) == tok) {
            pos_ += tok.size();
            return true;
        }
        return false;
    }

    Result<double> parse_comparison(int depth) {
        if (depth > kMaxDepth) return Result<double>::failure("FORMULA_DEPTH", "Formula nesting too deep");
        auto lhs = parse_add(depth + 1);
        if (!lhs) return lhs;
        skip_ws();
        if (match("<=")) {
            auto rhs = parse_add(depth + 1);
            if (!rhs) return rhs;
            return Result<double>::success(lhs.value() <= rhs.value() ? 1.0 : 0.0);
        }
        if (match(">=")) {
            auto rhs = parse_add(depth + 1);
            if (!rhs) return rhs;
            return Result<double>::success(lhs.value() >= rhs.value() ? 1.0 : 0.0);
        }
        if (match("==")) {
            auto rhs = parse_add(depth + 1);
            if (!rhs) return rhs;
            return Result<double>::success(std::fabs(lhs.value() - rhs.value()) < 1e-9 ? 1.0 : 0.0);
        }
        if (match("!=")) {
            auto rhs = parse_add(depth + 1);
            if (!rhs) return rhs;
            return Result<double>::success(std::fabs(lhs.value() - rhs.value()) >= 1e-9 ? 1.0 : 0.0);
        }
        if (match("<")) {
            auto rhs = parse_add(depth + 1);
            if (!rhs) return rhs;
            return Result<double>::success(lhs.value() < rhs.value() ? 1.0 : 0.0);
        }
        if (match(">")) {
            auto rhs = parse_add(depth + 1);
            if (!rhs) return rhs;
            return Result<double>::success(lhs.value() > rhs.value() ? 1.0 : 0.0);
        }
        return lhs;
    }

    Result<double> parse_add(int depth) {
        auto v = parse_mul(depth + 1);
        if (!v) return v;
        double acc = v.value();
        while (true) {
            if (match("+")) {
                auto rhs = parse_mul(depth + 1);
                if (!rhs) return rhs;
                acc += rhs.value();
            } else if (match("-")) {
                auto rhs = parse_mul(depth + 1);
                if (!rhs) return rhs;
                acc -= rhs.value();
            } else {
                break;
            }
        }
        return Result<double>::success(acc);
    }

    Result<double> parse_mul(int depth) {
        auto v = parse_unary(depth + 1);
        if (!v) return v;
        double acc = v.value();
        while (true) {
            if (match("*")) {
                auto rhs = parse_unary(depth + 1);
                if (!rhs) return rhs;
                acc *= rhs.value();
            } else if (match("/")) {
                auto rhs = parse_unary(depth + 1);
                if (!rhs) return rhs;
                if (std::fabs(rhs.value()) < 1e-12) {
                    return Result<double>::failure("FORMULA_DIV0", "Division by zero in formula");
                }
                acc /= rhs.value();
            } else {
                break;
            }
        }
        return Result<double>::success(acc);
    }

    Result<double> parse_unary(int depth) {
        if (match("-")) {
            auto v = parse_unary(depth + 1);
            if (!v) return v;
            return Result<double>::success(-v.value());
        }
        if (match("+")) return parse_unary(depth + 1);
        return parse_primary(depth + 1);
    }

    Result<double> parse_primary(int depth) {
        if (depth > kMaxDepth) return Result<double>::failure("FORMULA_DEPTH", "Formula nesting too deep");
        skip_ws();
        if (pos_ >= src_.size()) {
            return Result<double>::failure("FORMULA_EOF", "Unexpected end of formula");
        }
        if (match("(")) {
            auto v = parse_comparison(depth + 1);
            if (!v) return v;
            if (!match(")")) return Result<double>::failure("FORMULA_PAREN", "Missing closing ')'");
            return v;
        }
        char c = src_[pos_];
        if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') {
            size_t start = pos_;
            while (pos_ < src_.size() &&
                   (std::isdigit(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '.')) {
                ++pos_;
            }
            std::string tok(src_.substr(start, pos_ - start));
            char* end = nullptr;
            double d = std::strtod(tok.c_str(), &end);
            if (end != tok.c_str() + tok.size() || !std::isfinite(d)) {
                return Result<double>::failure("FORMULA_NUM", "Invalid number: " + tok);
            }
            return Result<double>::success(d);
        }
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            size_t start = pos_;
            while (pos_ < src_.size() &&
                   (std::isalnum(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '_')) {
                ++pos_;
            }
            std::string ident(src_.substr(start, pos_ - start));
            if (match("(")) {
                std::vector<double> args;
                if (!match(")")) {
                    while (true) {
                        auto arg = parse_comparison(depth + 1);
                        if (!arg) return arg;
                        args.push_back(arg.value());
                        if (match(")")) break;
                        if (!match(",")) {
                            return Result<double>::failure("FORMULA_ARGS", "Expected ',' or ')' in function call");
                        }
                    }
                }
                return eval_func(ident, args);
            }
            auto it = vals_.find(ident);
            if (it == vals_.end()) {
                return Result<double>::failure("FORMULA_IDENT", "Unknown field in formula: " + ident);
            }
            return Result<double>::success(it->second);
        }
        return Result<double>::failure("FORMULA_TOKEN", "Unexpected character in formula");
    }

    Result<double> eval_func(const std::string& fn, const std::vector<double>& args) {
        if (fn == "SUM") {
            double s = 0.0;
            for (double x : args) s += x;
            return Result<double>::success(s);
        }
        if (fn == "MIN") {
            if (args.empty()) return Result<double>::failure("FORMULA_ARGS", "MIN requires >= 1 argument");
            return Result<double>::success(*std::min_element(args.begin(), args.end()));
        }
        if (fn == "MAX") {
            if (args.empty()) return Result<double>::failure("FORMULA_ARGS", "MAX requires >= 1 argument");
            return Result<double>::success(*std::max_element(args.begin(), args.end()));
        }
        if (fn == "ROUND") {
            if (args.size() != 2) return Result<double>::failure("FORMULA_ARGS", "ROUND requires 2 arguments");
            double p = std::pow(10.0, std::round(args[1]));
            return Result<double>::success(std::round(args[0] * p) / p);
        }
        if (fn == "IF") {
            if (args.size() != 3) return Result<double>::failure("FORMULA_ARGS", "IF requires 3 arguments");
            return Result<double>::success(std::fabs(args[0]) > 1e-12 ? args[1] : args[2]);
        }
        return Result<double>::failure("FORMULA_FUNC", "Forbidden or unknown function: " + fn);
    }

    std::string_view src_;
    size_t pos_ = 0;
    const std::map<std::string, double>& vals_;
};

}  // namespace

Result<FormSchema> FormSchema::from_json(const JsonValue& j) {
    if (!j.is_object()) return Result<FormSchema>::failure("FORMS_JSON", "forms.json must be an object");
    FormSchema fs;
    if (const auto* v = j.get("folio"); v && v->is_string()) fs.folio = v->as_string();
    const auto* fields = j.get("fields");
    if (!fields || !fields->is_array()) {
        return Result<FormSchema>::failure("FORMS_FIELDS", "forms.json requires 'fields' array");
    }
    std::set<std::string> seen;
    for (const auto& fj : fields->as_array()) {
        if (!fj.is_object()) return Result<FormSchema>::failure("FORMS_FIELD", "Field must be an object");
        FormField f;
        const auto* id = fj.get("id");
        const auto* type = fj.get("type");
        if (!id || !id->is_string() || id->as_string().empty()) {
            return Result<FormSchema>::failure("FORMS_ID", "Form field missing id");
        }
        if (!type || !type->is_string() || !is_valid_field_type(type->as_string())) {
            return Result<FormSchema>::failure("FORMS_TYPE", "Invalid form field type");
        }
        f.id = id->as_string();
        if (!seen.insert(f.id).second) {
            return Result<FormSchema>::failure("FORMS_DUP", "Duplicate form field id: " + f.id);
        }
        f.type = type->as_string();
        if (const auto* p = fj.get("page"); p && p->is_number()) f.page = p->as_int();
        if (const auto* bb = fj.get("bbox"); bb && bb->is_array() && bb->as_array().size() == 4) {
            for (int k = 0; k < 4; ++k) f.bbox[size_t(k)] = bb->as_array()[size_t(k)].as_number();
        }
        if (const auto* r = fj.get("required"); r && r->is_bool()) f.required = r->as_bool();
        if (const auto* mn = fj.get("min"); mn && mn->is_number()) f.min_val = mn->as_number();
        if (const auto* mx = fj.get("max"); mx && mx->is_number()) f.max_val = mx->as_number();
        if (const auto* ml = fj.get("max_length"); ml && ml->is_number()) f.max_length = ml->as_int();
        if (const auto* fm = fj.get("formula"); fm && fm->is_string()) f.formula = fm->as_string();
        if (const auto* opts = fj.get("options"); opts && opts->is_array()) {
            for (const auto& o : opts->as_array()) {
                if (o.is_string()) f.options.push_back(o.as_string());
            }
        }
        fs.fields.push_back(std::move(f));
    }
    return Result<FormSchema>::success(std::move(fs));
}

JsonValue FormSchema::to_json() const {
    JsonValue::Object o;
    o["folio"] = folio;
    JsonValue::Array arr;
    for (const auto& f : fields) {
        JsonValue::Object fo;
        fo["id"] = f.id;
        fo["type"] = f.type;
        fo["page"] = f.page;
        JsonValue::Array bb;
        for (double v : f.bbox) bb.emplace_back(v);
        fo["bbox"] = std::move(bb);
        if (f.required) fo["required"] = true;
        if (f.min_val) fo["min"] = *f.min_val;
        if (f.max_val) fo["max"] = *f.max_val;
        if (f.max_length) fo["max_length"] = *f.max_length;
        if (f.formula) fo["formula"] = *f.formula;
        if (!f.options.empty()) {
            JsonValue::Array oa;
            for (const auto& op : f.options) oa.emplace_back(op);
            fo["options"] = std::move(oa);
        }
        arr.emplace_back(std::move(fo));
    }
    o["fields"] = std::move(arr);
    return JsonValue(std::move(o));
}

Result<double> evaluate_formula(std::string_view expr, const std::map<std::string, double>& values) {
    FormulaParser p(expr, values);
    return p.parse();
}

ValidationReport validate_form_values(const FormSchema& schema,
                                      const std::map<std::string, std::string>& text_values,
                                      std::map<std::string, double>* computed_out) {
    ValidationReport rep;
    std::map<std::string, double> num_vals;

    // First pass: validate direct (non-formula) fields and collect numeric values
    for (const auto& f : schema.fields) {
        if (f.formula) continue;
        auto it = text_values.find(f.id);
        std::string val = (it == text_values.end()) ? "" : it->second;
        if (f.required && val.empty()) {
            rep.add_error("FORM_REQUIRED", "Required field missing: " + f.id);
            continue;
        }
        if (val.empty()) continue;

        if (f.max_length && int(val.size()) > *f.max_length) {
            rep.add_error("FORM_MAXLEN", "Field exceeds max_length: " + f.id);
        }
        if (f.type == "number") {
            char* end = nullptr;
            double d = std::strtod(val.c_str(), &end);
            if (end != val.c_str() + val.size() || !std::isfinite(d)) {
                rep.add_error("FORM_NUMBER", "Invalid numeric value in field: " + f.id);
            } else {
                if (f.min_val && d < *f.min_val) rep.add_error("FORM_MIN", "Field below min: " + f.id);
                if (f.max_val && d > *f.max_val) rep.add_error("FORM_MAX", "Field above max: " + f.id);
                num_vals[f.id] = d;
            }
        } else if (f.type == "date") {
            if (!is_valid_iso_date(val)) {
                rep.add_error("FORM_DATE", "Invalid ISO date (YYYY-MM-DD) in field: " + f.id);
            }
        } else if (f.type == "checkbox") {
            if (val != "true" && val != "false") {
                rep.add_error("FORM_CHECKBOX", "Checkbox must be 'true' or 'false': " + f.id);
            } else {
                num_vals[f.id] = (val == "true") ? 1.0 : 0.0;
            }
        } else if (f.type == "choice") {
            if (std::find(f.options.begin(), f.options.end(), val) == f.options.end()) {
                rep.add_error("FORM_CHOICE", "Value not in allowed options for field: " + f.id);
            }
        }
    }

    // Second pass: evaluate declarative formulas
    for (const auto& f : schema.fields) {
        if (!f.formula) continue;
        auto res = evaluate_formula(*f.formula, num_vals);
        if (!res) {
            rep.add_error(res.error().code, "Field " + f.id + ": " + res.error().message);
        } else {
            num_vals[f.id] = res.value();
            if (computed_out) (*computed_out)[f.id] = res.value();
        }
    }

    return rep;
}

}  // namespace folio
