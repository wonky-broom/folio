#include "folio/markdown.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace folio {

namespace {

std::string trim(std::string_view sv) {
    size_t b = 0;
    while (b < sv.size() && (sv[b] == ' ' || sv[b] == '\t' || sv[b] == '\r')) ++b;
    size_t e = sv.size();
    while (e > b && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r')) --e;
    return std::string(sv.substr(b, e - b));
}

std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) {
            lines.emplace_back(text.substr(pos));
            break;
        }
        std::string_view ln = text.substr(pos, nl - pos);
        if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
        lines.emplace_back(ln);
        pos = nl + 1;
    }
    return lines;
}

// Word-wrap UTF-8 text into lines that fit within max_width_mm given approximate char width
std::vector<std::string> wrap_text(const std::string& text, double max_width_mm, double font_mm) {
    double char_w = font_mm * 0.52;
    size_t max_chars = std::max<size_t>(12, static_cast<size_t>(max_width_mm / char_w));
    std::vector<std::string> out;
    std::istringstream iss(text);
    std::string word, cur;
    while (iss >> word) {
        if (cur.empty()) {
            cur = word;
        } else if (cur.size() + 1 + word.size() <= max_chars) {
            cur.push_back(' ');
            cur += word;
        } else {
            out.push_back(cur);
            cur = word;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    if (out.empty()) out.push_back("");
    return out;
}

std::string format_page_path(int page_num) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "pages/%04d.fpg", page_num);
    return std::string(buf);
}

struct LayoutEngine {
    Document& doc;
    MarkdownOptions opts;
    int cur_page = 0;
    double cur_y = 0.0;
    double content_w = 0.0;

    LayoutEngine(Document& d, const MarkdownOptions& o) : doc(d), opts(o) {
        content_w = o.page_width_mm - 2.0 * o.margin_mm;
        new_page();
    }

    void new_page() {
        ++cur_page;
        doc.manifest.pages.push_back(PageDescriptor{
            format_page_path(cur_page), opts.page_width_mm, opts.page_height_mm, 0.0
        });
        FpgPage p;
        // Running header & footer as #artifact
        p.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "header", "", {}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {2.8}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.45, 0.45, 0.45, 1.0}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", doc.manifest.title, {opts.margin_mm, 12.0}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Stroke, 0, "", "", {0.82, 0.82, 0.82, 1.0}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::LineWidth, 0, "", "", {0.2}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::MoveTo, 0, "", "", {opts.margin_mm, 14.5}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::LineTo, 0, "", "", {opts.page_width_mm - opts.margin_mm, 14.5}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::DoStroke, 0, "", "", {}, {}});

        p.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "pagenum", "", {}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {2.8}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.45, 0.45, 0.45, 1.0}, {}});
        p.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "Page " + std::to_string(cur_page),
                              {opts.page_width_mm - opts.margin_mm - 15.0, opts.page_height_mm - 10.0}, {}});

        doc.pages.push_back(std::move(p));
        cur_y = opts.margin_mm + 4.0;
    }

    void ensure_space(double needed_mm) {
        if (cur_y + needed_mm > opts.page_height_mm - opts.margin_mm) {
            new_page();
        }
    }

    void draw_text_node(const std::string& node_id,
                        const std::string& text,
                        const std::string& font_id,
                        double font_mm,
                        double indent_mm,
                        double r, double g, double b,
                        double space_after_mm,
                        bool draw_quote_bar = false) {
        auto wrapped = wrap_text(text, content_w - indent_mm, font_mm);
        double line_h = font_mm * 1.45;
        ensure_space(line_h);

        int span_page = cur_page;
        double span_y0 = cur_y;
        double span_y1 = cur_y;

        auto flush_span = [&]() {
            if (span_y1 > span_y0) {
                doc.index.nodes[node_id].push_back(NodeSpan{
                    span_page, opts.margin_mm + indent_mm, span_y0,
                    content_w - indent_mm, span_y1 - span_y0
                });
            }
        };

        for (size_t i = 0; i < wrapped.size(); ++i) {
            if (cur_y + line_h > opts.page_height_mm - opts.margin_mm) {
                flush_span();
                new_page();
                span_page = cur_page;
                span_y0 = cur_y;
                span_y1 = cur_y;
            }
            auto& page = doc.pages.back();
            if (draw_quote_bar && i == 0) {
                page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.75, 0.75, 0.80, 1.0}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::BeginPath, 0, "", "", {}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Rect, 0, "", "",
                                         {opts.margin_mm + 2.0, cur_y, 1.0, line_h * double(wrapped.size())}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::DoFill, 0, "", "", {}, {}});
            }
            page.ops.push_back(FpgOp{FpgOpKind::Node, 0, node_id, "", {}, {}});
            page.ops.push_back(FpgOp{FpgOpKind::Font, 0, font_id, "", {font_mm}, {}});
            page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {r, g, b, 1.0}, {}});
            page.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", wrapped[i],
                                     {opts.margin_mm + indent_mm, cur_y + font_mm}, {}});
            cur_y += line_h;
            span_y1 = cur_y;
        }
        flush_span();
        cur_y += space_after_mm;
    }
};

}  // namespace

Document compile_markdown(std::string_view markdown, const MarkdownOptions& opts) {
    Document doc;
    auto lines = split_lines(markdown);

    // Infer title from first H1 if not provided
    std::string title = opts.title;
    if (title.empty()) {
        for (const auto& ln : lines) {
            if (ln.starts_with("# ")) {
                title = trim(ln.substr(2));
                break;
            }
        }
        if (title.empty()) title = "Untitled Folio Document";
    }

    doc.manifest.id = "urn:folio:sha256:" + Sha256::hex(markdown).substr(0, 16);
    doc.manifest.title = title;
    doc.manifest.authors = {opts.author};
    doc.manifest.lang = opts.lang;
    doc.manifest.created = opts.created;
    doc.manifest.origin = "native";
    doc.manifest.generator = "libfolio-markdown 1.0";
    doc.manifest.color_space = "srgb";

    auto load_font = [](const char* path) -> std::vector<uint8_t> {
        FILE* f = std::fopen(path, "rb");
        if (!f) return {'O', 'T', 'T', 'O', 0, 1, 0, 0};
        std::fseek(f, 0, SEEK_END);
        long sz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        std::vector<uint8_t> buf(sz > 0 ? size_t(sz) : 0);
        if (!buf.empty() && std::fread(buf.data(), 1, buf.size(), f) != buf.size()) buf.clear();
        std::fclose(f);
        return buf.empty() ? std::vector<uint8_t>{'O', 'T', 'T', 'O', 0, 1, 0, 0} : buf;
    };
    std::string body_asset = doc.add_asset("ttf", load_font("/usr/share/fonts/truetype/lato/Lato-Regular.ttf"));
    std::string bold_asset = doc.add_asset("ttf", load_font("/usr/share/fonts/truetype/lato/Lato-Bold.ttf"));
    std::string mono_asset = doc.add_asset("ttf", load_font("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"));
    doc.manifest.fonts["f_body"] = FontDescriptor{body_asset, "Lato", "normal", 400};
    doc.manifest.fonts["f_bold"] = FontDescriptor{bold_asset, "Lato", "normal", 700};
    doc.manifest.fonts["f_mono"] = FontDescriptor{mono_asset, "DejaVu Sans Mono", "normal", 400};

    doc.semantic.id = "root";
    doc.semantic.type = "doc";

    LayoutEngine layout(doc, opts);
    int next_id = 1;
    auto gen_id = [&]() { return "n" + std::to_string(next_id++); };

    size_t i = 0;
    while (i < lines.size()) {
        std::string t = trim(lines[i]);
        if (t.empty()) {
            ++i;
            continue;
        }

        // Fenced code block
        if (t.starts_with("```")) {
            ++i;
            std::string code;
            while (i < lines.size() && !trim(lines[i]).starts_with("```")) {
                if (!code.empty()) code.push_back('\n');
                code += lines[i];
                ++i;
            }
            if (i < lines.size()) ++i;  // skip closing ```
            std::string nid = gen_id();
            SemanticNode node;
            node.id = nid;
            node.type = "code";
            node.text = code;
            doc.semantic.children.push_back(std::move(node));
            layout.draw_text_node(nid, code, "f_mono", 3.2, 4.0, 0.12, 0.12, 0.16, 3.0);
            continue;
        }

        // Headings (# .. ######)
        if (t[0] == '#') {
            size_t lvl = 0;
            while (lvl < t.size() && lvl < 6 && t[lvl] == '#') ++lvl;
            if (lvl < t.size() && t[lvl] == ' ') {
                std::string htext = trim(t.substr(lvl + 1));
                std::string nid = gen_id();
                SemanticNode node;
                node.id = nid;
                node.type = "h" + std::to_string(lvl);
                node.text = htext;
                doc.semantic.children.push_back(std::move(node));
                double sizes[6] = {7.0, 5.6, 4.8, 4.2, 3.8, 3.5};
                layout.draw_text_node(nid, htext, "f_bold", sizes[lvl - 1], 0.0, 0.06, 0.06, 0.08, 3.0);
                ++i;
                continue;
            }
        }

        // Blockquote
        if (t.starts_with("> ")) {
            std::string qtext = trim(t.substr(2));
            ++i;
            while (i < lines.size() && trim(lines[i]).starts_with("> ")) {
                qtext += " " + trim(trim(lines[i]).substr(2));
                ++i;
            }
            std::string nid = gen_id();
            SemanticNode node;
            node.id = nid;
            node.type = "blockquote";
            node.text = qtext;
            doc.semantic.children.push_back(std::move(node));
            layout.draw_text_node(nid, qtext, "f_body", 3.7, 6.0, 0.25, 0.25, 0.30, 3.0, true);
            continue;
        }

        // Unordered list
        if (t.starts_with("- ") || t.starts_with("* ")) {
            SemanticNode list_node;
            list_node.id = gen_id();
            list_node.type = "list";
            list_node.ordered = false;
            while (i < lines.size()) {
                std::string lt = trim(lines[i]);
                if (!lt.starts_with("- ") && !lt.starts_with("* ")) break;
                std::string item_text = trim(lt.substr(2));
                std::string nid = gen_id();
                SemanticNode item;
                item.id = nid;
                item.type = "item";
                item.text = item_text;
                list_node.children.push_back(std::move(item));

                // Draw bullet as #artifact, item text bound to #node
                auto& page = doc.pages.back();
                layout.ensure_space(5.5);
                page.ops.push_back(FpgOp{FpgOpKind::Artifact, 0, "rule", "", {}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.15, 0.15, 0.15, 1.0}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Font, 0, "f_body", "", {3.8}, {}});
                page.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", "•",
                                         {opts.margin_mm + 2.0, layout.cur_y + 3.8}, {}});
                layout.draw_text_node(nid, item_text, "f_body", 3.8, 6.0, 0.12, 0.12, 0.12, 1.5);
                ++i;
            }
            doc.semantic.children.push_back(std::move(list_node));
            layout.cur_y += 2.0;
            continue;
        }

        // Markdown table
        if (t.front() == '|' && t.back() == '|') {
            SemanticNode tbl;
            tbl.id = gen_id();
            tbl.type = "table";
            bool first_row = true;
            while (i < lines.size()) {
                std::string rt = trim(lines[i]);
                if (rt.empty() || rt.front() != '|' || rt.back() != '|') break;
                // Skip separator row | --- | --- |
                bool is_sep = true;
                for (char c : rt) {
                    if (c != '|' && c != '-' && c != ':' && c != ' ') {
                        is_sep = false;
                        break;
                    }
                }
                if (is_sep) {
                    ++i;
                    continue;
                }
                SemanticNode tr;
                tr.id = gen_id();
                tr.type = "tr";
                std::vector<std::string> cells;
                size_t p = 1;
                while (p < rt.size()) {
                    size_t bar = rt.find('|', p);
                    if (bar == std::string::npos) break;
                    cells.push_back(trim(rt.substr(p, bar - p)));
                    p = bar + 1;
                }
                double col_w = cells.empty() ? layout.content_w : (layout.content_w / double(cells.size()));
                layout.ensure_space(6.5);
                double row_y = layout.cur_y;
                for (size_t c = 0; c < cells.size(); ++c) {
                    std::string cid = gen_id();
                    SemanticNode cell;
                    cell.id = cid;
                    cell.type = first_row ? "th" : "td";
                    cell.text = cells[c];
                    tr.children.push_back(std::move(cell));

                    double cx = opts.margin_mm + double(c) * col_w;
                    auto& page = doc.pages.back();
                    page.ops.push_back(FpgOp{FpgOpKind::Node, 0, cid, "", {}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Font, 0, first_row ? "f_bold" : "f_body", "", {3.5}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Fill, 0, "", "", {0.10, 0.10, 0.12, 1.0}, {}});
                    page.ops.push_back(FpgOp{FpgOpKind::Text, 0, "", cells[c], {cx + 1.0, row_y + 3.8}, {}});
                    doc.index.nodes[cid].push_back(NodeSpan{layout.cur_page, cx, row_y, col_w, 5.5});
                }
                layout.cur_y += 6.0;
                tbl.children.push_back(std::move(tr));
                first_row = false;
                ++i;
            }
            doc.semantic.children.push_back(std::move(tbl));
            layout.cur_y += 2.5;
            continue;
        }

        // Standard paragraph (join consecutive plain lines)
        std::string para = t;
        ++i;
        while (i < lines.size()) {
            std::string nt = trim(lines[i]);
            if (nt.empty() || nt[0] == '#' || nt.starts_with("- ") || nt.starts_with("* ") ||
                nt.starts_with("> ") || nt.starts_with("```") || (nt.front() == '|' && nt.back() == '|')) {
                break;
            }
            para += " " + nt;
            ++i;
        }
        std::string nid = gen_id();
        SemanticNode pnode;
        pnode.id = nid;
        pnode.type = "p";
        pnode.text = para;
        doc.semantic.children.push_back(std::move(pnode));
        layout.draw_text_node(nid, para, "f_body", 3.8, 0.0, 0.12, 0.12, 0.12, 3.0);
    }

    return doc;
}

}  // namespace folio
