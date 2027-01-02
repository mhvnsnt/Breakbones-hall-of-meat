#include "widget_text.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>

// The PC does this arithmetic with SSE floats, and here and there with the x87 at 53 bits. A step written in
// double is one of the second kind: it must stay so, or lines break one word later.
namespace amr::ui {
namespace {

constexpr double kSlack = 0.0001;
constexpr float kWide = 1.333333f;  // 0x01c47194, a little under 4 / 3

bool blank(char16_t c) { return c == u' ' || c == u'\t'; }

// iswpunct of the C library of the PC game (msvcr80). Above 0xFF it asks Windows (GetStringTypeW): these are the
// ranges of its answer, for the characters that one of the fonts has.
bool punctuation(char16_t c) {
    if (c < 0x80) return c > ' ' && c < 0x7f && !((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'));
    if (c < 0x100) return (c > 0xA0 && c < 0xC0) || c == 0xD7 || c == 0xF7;
    static constexpr char16_t kRanges[][2] = {
        {0x037E, 0x037E}, {0x0387, 0x0387}, {0x2010, 0x203B}, {0x3001, 0x3002}, {0x300A, 0x300F}, {0x30FB, 0x30FB},
        {0xFF01, 0xFF0F}, {0xFF1A, 0xFF1B}, {0xFF1F, 0xFF1F}, {0xFF3B, 0xFF3D}, {0xFF5B, 0xFF5B}, {0xFF62, 0xFF65},
    };
    for (const auto& range : kRanges)
        if (c <= range[1]) return c >= range[0];
    return false;
}

// The width of a character with the pair that it makes with the next one, in the order of the x87.
float with_pair(const Font& font, int block, char16_t first, char16_t second, float scale, float w) {
    return font.pairs.empty() ? w : float(double(font.pair(block, first, second)) * double(scale) + double(w));
}

// 0x004042e0
bool breaks(char16_t before, char16_t after) {
    return (punctuation(before) && before != u'\'') || blank(after);
}

char16_t at(std::u16string_view text, size_t i) { return i < text.size() ? text[i] : u'\0'; }

float larger(float a, float b) { return a >= b ? a : b; }

// The size of one character before the scale. A new line that has no picture takes `fallback`.
Extent character_size(const Font& font, int block, char16_t c, float fallback) {
    if (const auto* found = font.find(c, block))
        if (const int tall = font.tallest[size_t(block / font.count)]) return {float(found->w), float(tall)};
    return {0.f, c == u'\n' ? fallback : 0.f};
}

struct Pen {  // what the three functions below compute first
    const Font& font;
    int block;
    float x, y;        // scale
    float gap, drop;   // space after a character, under a line
    float line;        // height of a character of the font
    Pen(const TextMetrics& m, const char16_t* first) : font(*m.font), block(m.font->block(m.height)) {
        const float scale = float(font.scale(m.height));
        x = m.scale[0] * scale;
        y = m.scale[1] * scale;
        gap = (float(font.kerning) + m.spacing[0]) * x;
        drop = m.spacing[1] * y;
        line = default_size(font, first, m.height).h;
    }
};

}  // namespace

void Font::prepare() {
    const int blocks = resolutions.empty() ? 1 : int(resolutions.size());
    count = int(characters.size()) / blocks;
    tallest.assign(size_t(blocks), 1);
    for (int b = 0; b < blocks; ++b)
        for (int i = 0; i < count; ++i)
            tallest[size_t(b)] = std::max(tallest[size_t(b)], int(characters[size_t(b * count + i)].h));
    std::sort(remap.begin(), remap.end());
}

int Font::resolution(float height) const {
    const double wanted = double(height) - kSlack;
    int best = 0;
    for (int i = 1; i < int(resolutions.size()); ++i) {
        const double one = resolutions[size_t(i)], now = resolutions[size_t(best)];
        if (one > wanted && (wanted > now || std::fabs(now - height) > std::fabs(one - height))) best = i;
    }
    return best;
}

int Font::block(float height) const { return resolutions.empty() ? 0 : count * resolution(height); }

double Font::scale(float height) const {
    return resolutions.empty() ? 1. : double(height) / double(resolutions[size_t(resolution(height))]);
}

int Font::character(char16_t c) const {
    if (remapped) {
        const auto found = std::lower_bound(remap.begin(), remap.end(), std::make_pair(c, char16_t(0)));
        return found != remap.end() && found->first == c ? found->second : 0x7f;
    }
    if (c >= count || (!characters[c].h && c >= 0x20)) return 0x7f;
    return c;
}

const FontCharacter* Font::find(char16_t c, int block) const {
    const size_t i = size_t(block + character(c));
    if (i >= characters.size()) return nullptr;
    const auto& found = characters[i];
    return found.texture < textures.size() && textures[found.texture] ? &found : nullptr;
}

float Font::pair(int block, char16_t first, char16_t second) const {
    const size_t page = size_t(block / count);
    if (page + 1 >= pages.size()) return 0.f;
    const uint32_t key = uint32_t(first) << 16 | second;
    const auto end = pairs.begin() + pages[page + 1];
    // The keys are compared as signed numbers.
    const auto found = std::lower_bound(pairs.begin() + pages[page], end, int32_t(key),
                                        [](const Pair& a, int32_t b) { return int32_t(a.key) < b; });
    return found != end && found->key == key ? found->space : 0.f;
}

Extent default_size(const Font& font, const char16_t* first, float height) {
    const int block = font.block(height);
    auto size = character_size(font, block, first ? *first : u'0', 0.f);
    if (size.w == 0.f) {
        const auto* found = font.find(u'A', block);
        size = found ? Extent{float(found->w), float(font.tallest[size_t(block / font.count)])} : Extent{};
    }
    return size;
}

Extent measure(const TextMetrics& m, std::u16string_view text) {
    Extent size;
    if (!m.font) return size;
    const Pen pen(m, nullptr);
    for (size_t i = 0; i < text.size(); ++i) {
        const auto one = character_size(pen.font, pen.block, text[i], pen.line);
        float w = one.w * pen.x;
        const char16_t next = at(text, i + 1);
        if (next && !blank(next)) w = with_pair(pen.font, pen.block, text[i], next, pen.x, w + pen.gap);
        size.w = w + size.w;
        size.h = larger(size.h, m.spacing[1] * pen.y + one.h * pen.y);
    }
    return size;
}

int next_word(std::u16string_view text, int from) {
    if (from < 0 || !at(text, size_t(from))) return -1;
    size_t i = size_t(from) + 1;
    while (at(text, i) && !breaks(text[i - 1], text[i])) ++i;
    while (blank(at(text, i))) ++i;
    return int(i);
}

void wrap(const TextMetrics& m, float left, float right, float x, std::u16string_view text, std::vector<TextLine>& out) {
    if (text.empty()) return;
    const char16_t end = u'\n';  // the PC sizes an empty line with its end mark
    const Pen pen(m, &end);
    const float line = pen.line * pen.y, empty = default_size(pen.font, &end, m.height).w * pen.x;
    bool started = x != left;  // something stands on this line already
    size_t begin = 0;
    int cursor = 0, next = next_word(text, 0);
    while (at(text, begin)) {
        while (at(text, begin) == u'\n') {
            out.push_back({u"", empty, pen.drop + line});
            ++begin, ++cursor;
            started = false;
            x = left;
        }
        float reach = x, tall = 0.f, last = 0.f, before = 0.f, width = 0.f, height = 0.f;
        int characters = 0;
        bool fits = false;
        while (next != -1) {
            bool ended = false, over = false;
            for (int i = cursor; i < next; ++i) {
                const char16_t c = at(text, size_t(i));
                if (c == u'\n') {
                    cursor = i;
                    ended = true;
                    break;
                }
                const auto one = character_size(pen.font, pen.block, c, 0.f);
                last = one.w * pen.x;
                const char16_t after = at(text, size_t(i) + 1);
                if (after && !blank(after)) last = with_pair(pen.font, pen.block, c, after, pen.x, last + pen.gap);
                reach = last + reach;
                tall = larger(tall, one.h * pen.y + pen.drop);
                if (reach > right && !blank(c)) {
                    over = true;
                    break;
                }
                ++characters;
                before = tall;
            }
            if (over) break;
            width = reach - x;
            height = tall;
            fits = true;
            if (ended) {
                if (tall == 0.f) height = pen.drop + line;
                break;
            }
            cursor = next;
            next = next_word(text, next);
        }
        int taken = fits ? cursor - int(begin) : 0;
        if (taken < 0) {
            // Line breaks right after a cut word: from here the C library of the PC stops the game.
            cursor = int(begin);
            next = next_word(text, cursor);
            continue;
        }
        if (!fits && started) {
            // The word goes to the next line, whole.
            out.push_back({u"", 0.f, pen.drop + line});
        } else if (!fits && !characters) {
            if (!at(text, begin)) return;
            out.push_back({std::u16string(text.substr(begin, 1)), reach, tall});
            ++begin, ++cursor;
        } else {
            if (!taken) {
                // The word is wider than the line: it is cut.
                width = reach - last;
                height = before;
                cursor += characters;
                taken = characters;
            }
            out.push_back({std::u16string(text.substr(begin, size_t(taken))), width, height});
        }
        begin += size_t(taken);
        x = left;
        started = false;
        if (at(text, begin) == u'\n') ++begin, ++cursor;
    }
}

std::u16string clip(const TextMetrics& m, float left, float right, std::u16string_view text, bool keep_end, Extent* size) {
    std::u16string out;
    if (text.empty()) return out;
    const Pen pen(m, nullptr);
    const float room = right - left;
    const float line = pen.line * pen.y;
    float width = 0.f, height = pen.drop + line;
    const int count = int(text.size()), step = keep_end ? -1 : 1;
    for (int i = keep_end ? count - 1 : 0; i >= 0 && i < count;) {
        const char16_t c = text[size_t(i)];
        i += step;
        const auto one = character_size(pen.font, pen.block, c, line);
        float w = one.w * pen.x;
        if (w + width > room) break;
        const char16_t beside = i < 0 ? u'\0' : at(text, size_t(i));
        if (!blank(keep_end ? c : beside) && i > 0 && i < count)
            w = with_pair(pen.font, pen.block, text[size_t(i) - 1], text[size_t(i)], pen.x, w + pen.gap);
        width = w + width;
        height = larger(height, one.h * pen.y + pen.drop);
        out.push_back(c);
    }
    if (keep_end) std::reverse(out.begin(), out.end());
    if (size) *size = {width, height};
    return out;
}

namespace {

Extent node_size(const TextNode& node, float height) {
    if (node.picture) return {node.image[0] * node.scale[0], node.image[1] * node.scale[1]};
    TextMetrics m{node.style.font, {node.scale[0], node.scale[1]}, {node.style.spacing[0], node.style.spacing[1]}, height};
    return measure(m, node.text);
}

TextMetrics metrics_of(const TextNode& node, float height) {
    return {node.style.font, {node.scale[0], node.scale[1]}, {node.style.spacing[0], node.style.spacing[1]}, height};
}

float unit(float v) { return !(v >= 0.f) ? 0.f : 1.f >= v ? v : 1.f; }

// 0xC59730
float resolution_scale(const Font* font, const float* viewport) {
    float tall = 768.f, wide = 1024.f;
    if (font) {
        tall = font->resolutions.empty() ? tall : font->resolutions[size_t(font->resolution(viewport[1]))];
        wide = float(double(tall) * double(kWide));
    }
    const float x = viewport[0] / wide, y = viewport[1] / tall;
    return y >= x ? x : y;
}

// 0xCA87E0
void auto_scale(const TextRules& rules, float room_w, float room_h, float w, float h, float* scale) {
    if (rules.auto_scale == AutoScale::Resolution) {
        scale[0] = scale[1] = resolution_scale(rules.font, rules.viewport);
        return;
    }
    if (rules.auto_scale == AutoScale::None) return;
    const float least = rules.minimum_scale;
    const float x = larger(room_w / w, least), y = larger(room_h / h, least);
    scale[0] = x;
    scale[1] = y;
    if (rules.auto_scale != AutoScale::Justified) return;
    if (x * h > room_h) scale[0] = y;
    else scale[1] = x;
    scale[0] = unit(scale[0]);
    scale[1] = unit(scale[1]);
}

}  // namespace

Extent format(const TextRules& rules, const TextBox& box, const std::vector<TextNode>& source, std::vector<TextNode>& out) {
    out = source;
    const float start = box.x, right = box.x + box.w;
    const bool shrinks = rules.auto_scale == AutoScale::Normal || rules.auto_scale == AutoScale::Justified;
    float fit[2] = {1.f, 1.f}, scale[2] = {1.f, 1.f};
    if (rules.auto_scale == AutoScale::Resolution) auto_scale(rules, 0.f, 0.f, 0.f, 0.f, fit);
    float all_w = 0.f, all_h = 0.f;
    for (auto& node : out) {
        node.new_line = false;
        for (int k = 0; k < 2; ++k) {
            if (shrinks) node.scale[k] = 1.f;
            else if (!node.picture) node.scale[k] = box.scale[k];
            if (rules.auto_scale == AutoScale::Resolution) node.scale[k] *= fit[k];
        }
        const auto size = node_size(node, box.height);
        node.w = size.w;
        node.h = size.h;
        all_w = node.w + all_w;
        all_h = larger(all_h, node.h);
    }
    if (rules.auto_scale != AutoScale::Resolution) auto_scale(rules, box.w, box.h - box.y, all_w, all_h, scale);

    Extent size;
    float x = box.x, y = box.y, line = 0.f;
    size_t last = out.size();  // the node that ended the text, once it is clipped
    for (size_t i = 0; i < out.size() && last == out.size(); ++i) {
        if (out[i].w == 0.f && out[i].h == 0.f) continue;
        TextNode node = out[i];
        bool finish = true;
        if (node.picture) {
            node.w *= scale[0];
            node.h *= scale[1];
            const float end = x + node.w;
            if (double(end) > double(right) + kSlack && rules.clip == Clip::Wrap) {
                x = start + node.w;
                y = node.h + y;
                line = node.h;
            } else {
                const bool over = double(end) > double(right) + kSlack;
                x = end;
                if (!over || rules.clip != Clip::Normal) line = larger(node.h, line);
                if (over && rules.clip != Clip::None) last = i;
            }
            out[i] = node;
            continue;
        }
        const bool over = double(node.w) * double(scale[0]) + double(x) > double(right) + kSlack;
        const bool new_line = node.new_line || node.text.find(u'\n') != std::u16string::npos;
        if (over || new_line) {
            node.scale[0] *= scale[0];
            node.scale[1] *= scale[1];
        }
        const auto metrics = metrics_of(node, box.height);
        auto piece = [&](std::u16string text, float w, float h, bool begins) {
            TextNode made = node;
            made.text = std::move(text);
            made.w = w;
            made.h = h;
            made.new_line = begins;
            return made;
        };
        if ((over || new_line) && rules.clip == Clip::Wrap && node.new_line) {
            y = line + y;
            x = node.w * scale[0] + start;
            line = node.h;
            size.w = larger(size.w, node.w);
        } else if ((over || new_line) && rules.clip == Clip::Wrap) {
            std::vector<TextLine> lines;
            wrap(metrics, start, right, x, node.text, lines);
            const float used = x - start;
            size.w = larger(size.w, used);
            if (!lines.empty()) {
                finish = false;
                out[i].w = out[i].h = 0.f;
                const size_t replaced = i;
                for (size_t k = 0; k < lines.size(); ++k) {
                    const bool final = k + 1 == lines.size();
                    const bool nothing = !k && lines[k].text.empty() && lines[k].w == 0.f;
                    float reach = lines[k].w;
                    if (!nothing) {
                        ++i;
                        out.insert(out.begin() + ptrdiff_t(i), piece(lines[k].text, lines[k].w, lines[k].h, k > 0));
                        ++last;
                    }
                    if (!k) {
                        if (!nothing) {
                            reach = reach + used;
                            line = larger(line, lines[k].h);
                        }
                        y = line + y;
                        if (nothing) line = lines[k].h;
                        x = start;
                    } else {
                        if (!final) y = line + y;
                        line = lines[k].h;
                    }
                    size.w = larger(size.w, reach);
                    if (!final) continue;
                    if (k) x = start + lines[k].w;
                    else if (i + 1 < out.size()) out[(nothing ? replaced : i) + 1].new_line = true;
                }
            }
        } else if (over && (rules.clip == Clip::Ellipsis || rules.clip == Clip::Normal)) {
            finish = false;
            out[i].w = out[i].h = 0.f;
            float edge = right;
            Extent dots;
            const bool ellipsis = rules.clip == Clip::Ellipsis;
            if (ellipsis) {
                dots = measure(metrics, u"...");
                edge = right - dots.w;
            }
            Extent kept;
            auto text = clip(metrics, x, edge, node.text, (ellipsis ? node.style.align[0] : node.style.clip_align) == 2, &kept);
            out.insert(out.begin() + ptrdiff_t(++i), piece(std::move(text), kept.w, kept.h, false));
            if (ellipsis) out.insert(out.begin() + ptrdiff_t(++i), piece(u"...", dots.w, dots.h, false));
            x = ellipsis ? kept.w + dots.w + x : kept.w + x;
            line = larger(ellipsis ? larger(kept.h, dots.h) : kept.h, line);
            last = i;
            break;
        } else {
            x = node.w * scale[0] + x;
            line = larger(node.h * scale[1], line);
        }
        if (!finish) continue;
        if (shrinks) {
            node.w *= scale[0];
            node.h *= scale[1];
            node.scale[0] = scale[0];
            node.scale[1] = scale[1];
        }
        out[i] = node;
    }
    for (size_t i = last + 1; i < out.size(); ++i) out[i].w = out[i].h = 0.f;
    size.w = larger(size.w, x - start);
    size.h = line + y - box.y;
    return size;
}

void place(const TextRules& rules, const TextBox& box, const std::vector<TextNode>& nodes, std::vector<TextRun>& out) {
    out.clear();
    struct Line {
        std::vector<const TextNode*> nodes;
        float w = 0.f, h = 0.f;
    };
    std::vector<Line> lines(1);
    const bool upward = rules.clip == Clip::Wrap && rules.clip_align == 2;
    float x = box.x, y = upward ? box.h + box.y : box.y, w = 0.f, h = 0.f;
    const int count = int(nodes.size());
    for (int k = 0; k < count; ++k) {
        const auto& node = nodes[size_t(upward ? count - 1 - k : k)];
        bool opens = false;
        if (upward) {
            const double top = double(y) - double(node.h);
            y = float(top);
            if (!(top > double(box.y) - kSlack)) break;
            opens = true;
        } else if (k && rules.clip == Clip::Wrap && node.new_line) {
            const double top = double(h) + double(y);
            y = float(top);
            if (top + double(node.h) - double(box.y) > double(box.h) + kSlack) break;
            opens = true;
        }
        if (opens) {
            lines.emplace_back();
            x = box.x;
            w = h = 0.f;
        }
        if (!(node.w > 0.f) || !(node.h > 0.f)) continue;
        auto& line = lines.back();
        line.nodes.push_back(&node);
        x = node.w + x;
        w = larger(w, x - box.x);
        h = larger(h, node.h);
        line.w = w;
        line.h = h;
    }
    y = upward ? box.y + box.h : box.y;
    x = box.x;
    for (const auto& line : lines) {
        if (line.nodes.empty()) continue;
        if (upward) y -= line.h;
        x = box.x;
        if (rules.align_x == 1) x = box.w * .5f - line.w * .5f + box.x;
        else if (rules.align_x == 2) x = box.w - line.w + box.x;
        for (const auto* node : line.nodes) {
            float top = y;
            const int align = node->picture ? 0 : node->style.align[1];
            if (align == 1) top = line.h * .5f - node->h * .5f + y;
            else if (align == 2) top = line.h - node->h + y;
            out.push_back({node, x, top});
            x = node->w + x;
        }
        if (!upward) y += line.h;
    }
}

void draw_text(const TextMetrics& m, float x, float y, std::u16string_view text, bool whole, std::vector<Glyph>& out) {
    if (!m.font) return;
    const auto& font = *m.font;
    const int block = font.block(m.height);
    const double scale = font.scale(m.height);
    const float sx = float(double(m.scale[0]) * scale), sy = float(double(m.scale[1]) * scale);
    const float gap = (float(font.kerning) + m.spacing[0]) * sx;
    float pen = 0.f;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto* found = font.find(text[i], block);
        if (!found) continue;
        const float drop = float(found->offset) * sy;
        Glyph glyph{found, pen + x, drop + y, float(found->w) * sx, float(found->h) * sy};
        if (whole) {
            glyph.x = float(std::floor(double(glyph.x) + .5));
            glyph.y = float(std::floor(double(y) + .5) + double(drop));
        }
        out.push_back(glyph);
        const char16_t next = at(text, i + 1);
        float advance = glyph.w;
        if (next && !blank(next)) advance = with_pair(font, block, text[i], next, sx, advance) + gap;
        pen = advance + pen;
    }
}

void paragraph(const Font& font, float height, float y, float width, std::u16string_view text, std::vector<ParagraphLine>& out) {
    const int block = font.block(height);
    const float scale = float(font.scale(height));
    for (size_t first = 0; first < text.size();) {
        size_t i = first, end = 0;  // `end`: the last place to break
        bool space = false;         // one was at a space: the ones inside a word do not count any more
        float w = 0.f, tall = 0.f, down = 0.f;
        for (char16_t c = text[i]; c && c != u'\n';) {
            float high = 0.f;
            if (const auto* found = font.find(c, block)) {
                w = float(found->w) * scale + w;
                high = float(font.tallest[size_t(block / font.count)]);
            }
            const char16_t next = at(text, i + 1);
            if (next != u' ' && next != u'\t') w = with_pair(font, block, c, next, scale, float(font.kerning) * scale + w);
            tall = larger(tall, high * scale);
            if (w > width) break;
            c = at(text, ++i);
            const bool here = c == u' ' || c == u'\n' || !c;
            if (here || !space) {
                end = i, down = tall;
                space = space || here;
            }
            if (c == u'\n' && at(text, i + 1) == c) down *= 2.f;
        }
        if (end <= first) return;  // the PC stops here too: a new line in front, or a character wider than all
        out.push_back({first, end - first, y});
        y = down + y;
        for (first = end; first < text.size() && (text[first] == u' ' || text[first] == u'\n');) ++first;
    }
}

namespace {
float clamped(const StringPlace& p, float top, float h) {
    if (p.clamp == 0.f) return h;
    const float end = top + h, room = end - top;
    const float part = p.clamp * h;
    const float size = part == 0.f || part > h ? h : part;
    return room >= size ? size : room;
}

float at_least(float size, float least) { return double(least) > kSlack && size < least ? least : size; }

// 0x01c4d41c: 9 / 16 of the width, over 768.
float with_padding(const StringPlace& p, int across, float text) {
    const float pad = float(double(p.viewport[0]) * double(0.00073242176f) * double(p.padding[across]));
    return float(double(pad) + double(pad) + double(text));
}
}  // namespace

bool string_box(const StringPlace& p, TextBox& box) {
    enum { Left, Top, Right, Bottom };
    const auto resolved = [&](int face) { return (p.resolved >> face & 1) != 0; };
    // The face that a text gives a size to is the free one: the right one, unless only that one is docked.
    const int side = p.docked[Right] && !p.docked[Left] ? Right : Left;
    const int other = Right - side;
    const int down = p.docked[Bottom] && !p.docked[Top] ? Bottom : Top, far_down = Top + Bottom - down;
    const bool both_down = p.docked[Top] && p.docked[Bottom];
    if (!resolved(down) || !resolved(side)) return false;
    if ((!p.auto_height || both_down) && !resolved(far_down)) return false;
    if ((!p.auto_width || (p.docked[Left] && p.docked[Right])) && !resolved(other)) return false;

    const double scale = resolution_scale(p.font, p.viewport);
    const float pad_x = float(double(p.padding[0]) * scale), pad_y = float(double(p.padding[1]) * scale);
    const float left = p.edges[Left], top = p.edges[Top], tall = text_height(p.viewport[0]);
    float w = p.edges[Right] - left, h = p.edges[Bottom] - top;
    h = clamped(p, top, h);
    box.x = float(double(pad_x) + double(left));
    box.y = float(double(pad_y) + double(top));
    if (p.auto_width) {
        if (!p.docked[Left] || !p.docked[Right]) {
            if (!p.docked[Right]) {
                w = p.viewport[0] - left;
            } else {
                box.x = 0.f;
                w = p.edges[Right];
            }
        }
        w = at_least(w, p.least_width);
    }
    if (p.auto_height) {
        if (!both_down) {
            if (!p.docked[Bottom]) {
                h = tall - top;
            } else {
                box.y = 0.f;
                h = p.edges[Bottom];
            }
        }
        h = at_least(h, p.least_height);
    }
    box.w = w - (pad_x + pad_x);
    box.h = box.y + (h - (pad_y + pad_y));
    box.height = tall;
    return true;
}

float string_width(const StringPlace& p, float text) { return at_least(with_padding(p, 0, text), p.least_width); }
float string_height(const StringPlace& p, float text) { return at_least(with_padding(p, 1, text), p.least_height); }

int text_faces(const bool* docked, bool auto_width, bool auto_height, int face, int* out) {
    enum { Left, Top, Right, Bottom };
    const int across = docked[Right] && !docked[Left] ? Right : Left, far_across = Right - across;
    const int down = docked[Bottom] && !docked[Top] ? Bottom : Top, far_down = Top + Bottom - down;
    const bool both_across = docked[Left] && docked[Right], both_down = docked[Top] && docked[Bottom];
    int n = 0;
    const auto after = [&](std::initializer_list<int> faces) {
        for (const int f : faces) out[n++] = f;
    };
    if (auto_width && auto_height) {
        if ((face == far_down && !both_down) || (face == far_across && !both_across)) after({down, across});
    } else if (auto_width) {
        if (face == far_across && !both_across) after({far_down, down, across});
        else if (face == far_down && !both_down && !docked[face]) after({down});
    } else if (auto_height) {
        if (face == far_down && !both_down) after({far_across, across, down});
        else if (face == far_across && !both_across && !docked[face]) after({across});
    } else if (face == far_down && !docked[face]) {
        after({down});
    } else if (face == down && !docked[face]) {
        after({far_across});
    } else if (face == far_across && !both_across && !docked[face]) {
        after({across});
    }
    return n;
}

void string_origin(const StringPlace& p, const uint8_t* align, const float* text, float* out) {
    const float scale = text_height(p.viewport[0]) * 0.0013020834f;  // 0x01c4bd8c, one part in 768
    for (int i = 0; i < 2; ++i) {
        const float pad = p.padding[i] * scale, low = p.edges[i], high = p.edges[2 + i];
        const float end = high - pad, both = pad + pad;
        const float room = (i ? clamped(p, low, high - low) : high - low) - both, from = low + pad;
        if (align[i] == 1) {
            out[i] = room * .5f - text[i] * .5f + from;
            out[2 + i] = text[i];
        } else if (align[i] == 2) {
            out[i] = end - text[i];  // from the edge of the widget, not of the clamp region
            out[2 + i] = end - out[i];
        } else {
            out[i] = align[i] ? 0.f : from;
            out[2 + i] = align[i] ? 0.f : room;
        }
    }
}

void shadow_origin(const Font& font, float height, const float* parts, bool whole, float* x, float* y) {
    const int block = font.block(height);
    const float tall = font.find(u'A', block) || font.find(u'0', block) ? float(font.tallest[size_t(block / font.count)]) : 0.f;
    const float line = tall * float(font.scale(height));
    if (whole) {
        *x = float(std::floor(double(*x) + .5));
        *y = float(std::floor(double(*y)));  // not the nearest one, unlike x
    }
    *x += larger(parts[0] * line, 1.f);
    *y += larger(parts[1] * line, 1.f);
}

}  // namespace amr::ui
