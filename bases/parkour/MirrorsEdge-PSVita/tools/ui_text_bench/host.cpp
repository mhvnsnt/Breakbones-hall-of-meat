// Our side of tools/ui_text_bench: reads fonts and cases on the input, one a line, writes one answer a line.
#include <cstdio>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "core/ui/widget_text.h"

using namespace amr::ui;

namespace {

float number(std::istream& in) {
    std::string word;
    in >> word;
    const uint32_t bits = uint32_t(std::stoul(word, nullptr, 16));
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
}
int whole(std::istream& in) {
    int v = 0;
    in >> v;
    return v;
}
std::u16string text(std::istream& in) {
    std::string word;
    in >> word;
    std::u16string out;
    for (size_t i = 1; i + 4 <= word.size(); i += 4) out.push_back(char16_t(std::stoul(word.substr(i, 4), nullptr, 16)));
    return out;
}
std::string hex(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    char word[12];
    std::snprintf(word, sizeof word, "%08x", bits);
    return word;
}
std::string token(const std::u16string& s) {
    std::string out = "x";
    char word[8];
    for (char16_t c : s) {
        std::snprintf(word, sizeof word, "%04x", unsigned(c));
        out += word;
    }
    return out;
}

Font read_font(std::istream& in) {
    Font font;
    for (int n = whole(in); n > 0; --n) font.resolutions.push_back(number(in));
    font.kerning = whole(in);
    font.remapped = whole(in) != 0;
    for (int n = whole(in); n > 0; --n) font.textures.push_back(uint8_t(whole(in)));
    for (int n = whole(in); n > 0; --n) {
        const int from = whole(in), to = whole(in);
        font.remap.emplace_back(char16_t(from), char16_t(to));
    }
    font.characters.resize(size_t(whole(in)));
    for (auto& c : font.characters) {
        c.u = int16_t(whole(in)), c.v = int16_t(whole(in)), c.w = int16_t(whole(in)), c.h = int16_t(whole(in));
        c.offset = int16_t(whole(in)), c.texture = uint8_t(whole(in));
    }
    for (int n = whole(in); n > 0; --n) font.pages.push_back(whole(in));
    for (int n = whole(in); n > 0; --n) {
        const int key = whole(in);
        font.pairs.push_back({uint32_t(key), number(in)});
    }
    font.prepare();
    return font;
}

}  // namespace

int main() {
    std::vector<Font> fonts;
    fonts.reserve(64);
    std::string row;
    while (std::getline(std::cin, row)) {
        std::istringstream in(row);
        std::string kind;
        in >> kind;
        std::ostringstream out;
        if (kind == "F") {
            if (fonts.size() == 64) return 1;
            fonts.push_back(read_font(in));
            continue;
        }
        if (kind == "T") {
            TextRules rules;
            rules.font = &fonts.at(size_t(whole(in)));
            rules.clip = Clip(whole(in));
            rules.clip_align = uint8_t(whole(in));
            rules.align_x = uint8_t(whole(in));
            rules.auto_scale = AutoScale(whole(in));
            rules.minimum_scale = number(in);
            for (float& v : rules.viewport) v = number(in);
            TextBox box;
            box.x = number(in), box.y = number(in), box.w = number(in), box.h = number(in);
            box.scale[0] = number(in), box.scale[1] = number(in), box.height = number(in);
            std::vector<TextNode> source(size_t(whole(in))), nodes;
            for (auto& node : source) {
                node.style.font = &fonts.at(size_t(whole(in)));
                for (float& v : node.style.spacing) v = number(in);
                for (uint8_t& v : node.style.align) v = uint8_t(whole(in));
                node.style.clip_align = uint8_t(whole(in));
                node.text = text(in);
            }
            const auto size = format(rules, box, source, nodes);
            out << hex(size.w) << ' ' << hex(size.h) << ' ' << nodes.size();
            for (const auto& node : nodes) {
                out << ' ' << hex(node.w) << ' ' << hex(node.h) << ' ' << node.new_line;
                if (node.w == 0.f && node.h == 0.f) out << " -";
                else out << ' ' << hex(node.scale[0]) << ' ' << hex(node.scale[1]) << ' ' << token(node.text);
            }
            std::vector<TextRun> runs;
            place(rules, box, nodes, runs);
            out << ' ' << runs.size();
            for (const auto& run : runs) out << ' ' << hex(run.x) << ' ' << hex(run.y) << ' ' << token(run.node->text);
            std::cout << out.str() << '\n';
            continue;
        }
        if (kind == "B" || kind == "A" || kind == "O") {
            StringPlace place;
            place.font = &fonts.at(size_t(whole(in)));
            for (float& v : place.viewport) v = number(in);
            for (float& v : place.edges) v = number(in);
            for (bool& v : place.docked) v = whole(in) != 0;
            place.resolved = uint8_t(whole(in));
            const int by_text = whole(in);
            place.auto_width = by_text & 1, place.auto_height = by_text & 2;
            place.least_width = number(in);
            place.least_height = number(in);
            place.clamp = number(in);
            for (float& v : place.padding) v = number(in);
            const float text = number(in), text_tall = number(in);
            if (kind == "A") {
                out << hex(string_height(place, text_tall)) << ' ' << hex(string_width(place, text));
            } else if (kind == "O") {
                const float size[2] = {text, text_tall};
                uint8_t align[2];
                for (uint8_t& v : align) v = uint8_t(whole(in));
                float at[4];
                string_origin(place, align, size, at);
                out << hex(at[0]) << ' ' << hex(at[1]) << ' ' << hex(at[2]) << ' ' << hex(at[3]);
            } else {
                TextBox box;
                if (!string_box(place, box)) out << "not yet";
                else out << hex(box.x) << ' ' << hex(box.y) << ' ' << hex(box.w) << ' ' << hex(box.h) << ' ' << hex(box.height);
            }
            std::cout << out.str() << '\n';
            continue;
        }
        if (kind == "P") {
            const float width = number(in), height = number(in), x = number(in), y = number(in), away = number(in);
            std::cout << hex(seen(x, width * .5f, away, width)) << ' ' << hex(seen(y, height * .5f, away, width)) << '\n';
            continue;
        }
        if (kind == "K") {
            bool docked[4], done[4] = {};
            for (bool& v : docked) v = whole(in) != 0;
            const int by_text = whole(in), face = whole(in);
            const auto walk = [&](const auto& self, int f) -> void {
                if (done[f]) return;
                int before[3];
                const int n = text_faces(docked, by_text & 1, by_text & 2, f, before);
                for (int i = 0; i < n; ++i) self(self, before[i]);
                done[f] = true;
                out << f << ' ';
            };
            walk(walk, face);
            std::cout << out.str() << "ok\n";
            continue;
        }
        if (kind == "S") {
            const Font& font = fonts.at(size_t(whole(in)));
            const float height = number(in), parts[2] = {number(in), number(in)};
            const bool rounds = whole(in) != 0;
            float x = number(in), y = number(in);
            const float at[2] = {x, y};
            shadow_origin(font, height, parts, rounds, &x, &y);
            std::cout << hex(x) << ' ' << hex(y) << ' ' << hex(at[0]) << ' ' << hex(at[1]) << '\n';
            continue;
        }
        TextMetrics m;
        m.font = &fonts.at(size_t(whole(in)));
        m.height = number(in);
        for (float& v : m.scale) v = number(in);
        for (float& v : m.spacing) v = number(in);
        if (kind == "M") {
            const auto size = measure(m, text(in));
            out << hex(size.w) << ' ' << hex(size.h);
        } else if (kind == "W") {
            const float left = number(in), right = number(in), x = number(in);
            std::vector<TextLine> lines;
            wrap(m, left, right, x, text(in), lines);
            out << lines.size();
            for (const auto& line : lines) out << ' ' << hex(line.w) << ' ' << hex(line.h) << ' ' << token(line.text);
        } else if (kind == "C") {
            const float left = number(in), right = number(in);
            const bool end = whole(in) != 0;
            Extent size;
            size.w = right;
            const auto kept = clip(m, left, right, text(in), end, &size);
            out << hex(size.w) << ' ' << hex(size.h) << ' ' << token(kept);
        } else if (kind == "L") {
            const float x = number(in), y = number(in), right = number(in);
            std::vector<ParagraphLine> lines;
            const auto all = text(in);
            paragraph(*m.font, m.height, y, right, all, lines);
            out << lines.size();
            for (const auto& line : lines) out << ' ' << hex(x) << ' ' << hex(line.y) << ' ' << token(all.substr(line.first, line.count));
        } else if (kind == "D") {
            const float x = number(in), y = number(in);
            const bool rounds = whole(in) != 0;
            std::vector<Glyph> glyphs;
            draw_text(m, x, y, text(in), rounds, glyphs);
            out << glyphs.size();
            for (const auto& g : glyphs) out << ' ' << hex(g.x) << ' ' << hex(g.y) << ' ' << hex(g.w + g.x) << ' ' << hex(g.h + g.y);
        } else {
            return 1;
        }
        std::cout << out.str() << '\n';
    }
    return 0;
}
