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

// Linear-time Thompson NFA matcher for RFC 9485 I-Regexp (guaranteed O(N*M), zero ReDoS)
struct IRegexp {
    struct CharClass {
        bool negated = false;
        bool dot = false;
        std::vector<std::pair<unsigned char, unsigned char>> ranges;
        bool matches(unsigned char c) const {
            if (dot) return c != '\n' && c != '\r';
            bool hit = false;
            for (const auto& [lo, hi] : ranges) {
                if (c >= lo && c <= hi) { hit = true; break; }
            }
            return negated ? !hit : hit;
        }
    };
    struct State {
        enum Kind { Match, Split, Class } kind = Match;
        CharClass cls;
        int out = -1;
        int out1 = -1;
    };

    std::vector<State> states;
    int start = -1;
    bool valid = false;

    struct Parser {
        std::string_view pat;
        size_t pos = 0;
        std::vector<State>& st;
        bool ok = true;

        int add_state(State s) {
            if (st.size() > 2048) { ok = false; return 0; }
            st.push_back(std::move(s));
            return int(st.size() - 1);
        }

        struct IdxFrag {
            int start = -1;
            std::vector<std::pair<int, int>> outs;
        };

        void patch(const std::vector<std::pair<int, int>>& outs, int target) {
            for (auto [idx, which] : outs) {
                if (which == 0) st[size_t(idx)].out = target;
                else st[size_t(idx)].out1 = target;
            }
        }

        IdxFrag parse_alt(int depth) {
            if (depth > 32 || !ok) { ok = false; return {}; }
            IdxFrag lhs = parse_cat(depth + 1);
            while (ok && pos < pat.size() && pat[pos] == '|') {
                ++pos;
                IdxFrag rhs = parse_cat(depth + 1);
                State sp; sp.kind = State::Split; sp.out = lhs.start; sp.out1 = rhs.start;
                int si = add_state(sp);
                IdxFrag f; f.start = si;
                f.outs = std::move(lhs.outs);
                f.outs.insert(f.outs.end(), rhs.outs.begin(), rhs.outs.end());
                lhs = std::move(f);
            }
            return lhs;
        }

        IdxFrag parse_cat(int depth) {
            if (depth > 32 || !ok) { ok = false; return {}; }
            bool has = false;
            IdxFrag acc;
            while (ok && pos < pat.size() && pat[pos] != '|' && pat[pos] != ')') {
                IdxFrag next = parse_quant(depth + 1);
                if (!ok) return {};
                if (!has) { acc = std::move(next); has = true; }
                else { patch(acc.outs, next.start); acc.outs = std::move(next.outs); }
            }
            if (!has) {
                State sp; sp.kind = State::Split;
                int si = add_state(sp);
                return {si, {{si, 0}}};
            }
            return acc;
        }

        IdxFrag clone_frag_atom(size_t atom_start, int depth) {
            size_t saved = pos;
            pos = atom_start;
            IdxFrag f = parse_atom(depth + 1);
            pos = saved;
            return f;
        }

        IdxFrag parse_quant(int depth) {
            size_t atom_start = pos;
            IdxFrag f = parse_atom(depth + 1);
            if (!ok || pos >= pat.size()) return f;
            char q = pat[pos];
            if (q == '*') {
                ++pos;
                State sp; sp.kind = State::Split; sp.out = f.start;
                int si = add_state(sp);
                patch(f.outs, si);
                return {si, {{si, 1}}};
            } else if (q == '+') {
                ++pos;
                State sp; sp.kind = State::Split; sp.out = f.start;
                int si = add_state(sp);
                patch(f.outs, si);
                return {f.start, {{si, 1}}};
            } else if (q == '?') {
                ++pos;
                State sp; sp.kind = State::Split; sp.out = f.start;
                int si = add_state(sp);
                f.outs.push_back({si, 1});
                return {si, std::move(f.outs)};
            } else if (q == '{') {
                size_t close = pat.find('}', pos + 1);
                if (close == std::string_view::npos) { ok = false; return {}; }
                std::string_view inner = pat.substr(pos + 1, close - pos - 1);
                pos = close + 1;
                size_t comma = inner.find(',');
                int mn = 0, mx = -1;
                auto parse_int = [](std::string_view s, int& v) {
                    if (s.empty()) return false;
                    v = 0;
                    for (char c : s) {
                        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
                        v = v * 10 + (c - '0');
                        if (v > 64) return false;
                    }
                    return true;
                };
                if (comma == std::string_view::npos) {
                    if (!parse_int(inner, mn)) { ok = false; return {}; }
                    mx = mn;
                } else {
                    if (!parse_int(inner.substr(0, comma), mn)) { ok = false; return {}; }
                    auto rest = inner.substr(comma + 1);
                    if (!rest.empty()) {
                        if (!parse_int(rest, mx) || mx < mn) { ok = false; return {}; }
                    }
                }
                IdxFrag res; bool has = false;
                auto append = [&](IdxFrag part) {
                    if (!has) { res = std::move(part); has = true; }
                    else { patch(res.outs, part.start); res.outs = std::move(part.outs); }
                };
                for (int i = 0; i < mn; ++i) {
                    append(i == 0 ? std::move(f) : clone_frag_atom(atom_start, depth));
                }
                if (mx < 0) {
                    IdxFrag rep = (mn == 0) ? std::move(f) : clone_frag_atom(atom_start, depth);
                    State sp; sp.kind = State::Split; sp.out = rep.start;
                    int si = add_state(sp);
                    patch(rep.outs, si);
                    append({si, {{si, 1}}});
                } else {
                    for (int i = mn; i < mx; ++i) {
                        IdxFrag opt = (i == 0) ? std::move(f) : clone_frag_atom(atom_start, depth);
                        State sp; sp.kind = State::Split; sp.out = opt.start;
                        int si = add_state(sp);
                        opt.outs.push_back({si, 1});
                        append({si, std::move(opt.outs)});
                    }
                }
                if (!has) {
                    State sp; sp.kind = State::Split;
                    int si = add_state(sp);
                    return {si, {{si, 0}}};
                }
                return res;
            }
            return f;
        }

        void add_escape_class(char e, CharClass& cls) {
            if (e == 'd') cls.ranges.push_back({'0', '9'});
            else if (e == 's') { cls.ranges.push_back({' ', ' '}); cls.ranges.push_back({'\t', '\t'}); }
            else if (e == 'w') {
                cls.ranges.push_back({'a', 'z'}); cls.ranges.push_back({'A', 'Z'});
                cls.ranges.push_back({'0', '9'}); cls.ranges.push_back({'_', '_'});
            } else {
                unsigned char uc = static_cast<unsigned char>(e);
                cls.ranges.push_back({uc, uc});
            }
        }

        IdxFrag parse_atom(int depth) {
            if (!ok || pos >= pat.size()) { ok = false; return {}; }
            char c = pat[pos++];
            if (c == '(') {
                IdxFrag inner = parse_alt(depth + 1);
                if (!ok || pos >= pat.size() || pat[pos] != ')') { ok = false; return {}; }
                ++pos;
                return inner;
            }
            State s; s.kind = State::Class;
            if (c == '.') {
                s.cls.dot = true;
            } else if (c == '\\') {
                if (pos >= pat.size()) { ok = false; return {}; }
                add_escape_class(pat[pos++], s.cls);
            } else if (c == '[') {
                if (pos < pat.size() && pat[pos] == '^') { s.cls.negated = true; ++pos; }
                bool closed = false;
                while (pos < pat.size()) {
                    if (pat[pos] == ']') { ++pos; closed = true; break; }
                    unsigned char lo = 0;
                    if (pat[pos] == '\\' && pos + 1 < pat.size()) {
                        char e = pat[pos + 1]; pos += 2;
                        if (e == 'd' || e == 's' || e == 'w') { add_escape_class(e, s.cls); continue; }
                        lo = static_cast<unsigned char>(e);
                    } else {
                        lo = static_cast<unsigned char>(pat[pos++]);
                    }
                    if (pos + 1 < pat.size() && pat[pos] == '-' && pat[pos + 1] != ']') {
                        ++pos;
                        unsigned char hi = static_cast<unsigned char>(pat[pos++]);
                        if (hi < lo) { ok = false; return {}; }
                        s.cls.ranges.push_back({lo, hi});
                    } else {
                        s.cls.ranges.push_back({lo, lo});
                    }
                }
                if (!closed) { ok = false; return {}; }
            } else {
                unsigned char uc = static_cast<unsigned char>(c);
                s.cls.ranges.push_back({uc, uc});
            }
            int si = add_state(std::move(s));
            return {si, {{si, 0}}};
        }
    };

    explicit IRegexp(std::string_view pat) {
        if (!pat.empty() && pat.front() == '^') pat.remove_prefix(1);
        if (!pat.empty() && pat.back() == '$') pat.remove_suffix(1);
        Parser p{pat, 0, states, true};
        auto f = p.parse_alt(0);
        if (!p.ok || p.pos != pat.size()) { valid = false; return; }
        State m; m.kind = State::Match;
        int mi = p.add_state(m);
        p.patch(f.outs, mi);
        start = f.start;
        valid = p.ok && start >= 0;
    }

    bool full_match(std::string_view s) const {
        if (!valid) return false;
        std::vector<int> cur, next;
        std::vector<int> seen(states.size(), 0);
        int gen = 1;
        auto add_st = [&](auto&& self, int idx, std::vector<int>& lst) -> void {
            if (idx < 0 || size_t(idx) >= states.size() || seen[size_t(idx)] == gen) return;
            seen[size_t(idx)] = gen;
            const auto& st = states[size_t(idx)];
            if (st.kind == State::Split) { self(self, st.out, lst); self(self, st.out1, lst); }
            else lst.push_back(idx);
        };
        add_st(add_st, start, cur);
        for (unsigned char c : s) {
            next.clear(); ++gen;
            for (int idx : cur) {
                const auto& st = states[size_t(idx)];
                if (st.kind == State::Class && st.cls.matches(c)) add_st(add_st, st.out, next);
            }
            cur.swap(next);
            if (cur.empty()) return false;
        }
        for (int idx : cur) {
            if (states[size_t(idx)].kind == State::Match) return true;
        }
        return false;
    }
};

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
        if (const auto* pt = fj.get("pattern"); pt && pt->is_string()) f.pattern = pt->as_string();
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
        if (f.pattern) fo["pattern"] = *f.pattern;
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
        if (f.pattern && !f.pattern->empty()) {
            IRegexp re(*f.pattern);
            if (!re.valid) {
                rep.add_error("FORM_PATTERN_INVALID", "Invalid I-Regexp pattern on field: " + f.id);
            } else if (!re.full_match(val)) {
                rep.add_error("FORM_PATTERN", "Field value does not match pattern: " + f.id);
            }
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
