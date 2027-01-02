#include "host/ui_picture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>

#include "core/texture.h"
#include "core/ui/draw_batches.h"
#include "core/ui/widget_objects.h"
#include "vita/me_ui_gxm.h"

namespace amr {
namespace {

struct Pixels {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    bool clamp = false;  // across
    bool plain = false;  // a mask without its sRGB curve
    std::vector<Pixels> smaller;
};

const Linker* packages = nullptr;

Pixels read(Object* object, TextureCacheSet& caches) {
    if (packages) object = const_cast<Object*>(ui::readable(*packages, object));
    Pixels out;
    TextureData data;
    if (object->cls && std::string(object->cls->path()).find("Material") != std::string::npos) {
        std::fprintf(stderr, "material\t%s\tnot drawn\n", object->cls->path().c_str());
        out.w = -1;
        return out;
    }
    std::string error;
    if (load_texture(object, caches, 0, &data, &error) && !data.mips.empty() &&
        decode_texture_mip(data.mips.front(), data.format, &out.rgba, &error)) {
        out.w = data.mips.front().width;
        out.h = data.mips.front().height;
        out.clamp = apt::property(object, "AddressX").as<uint8_t>(PropKind::Byte) == 1;
        for (size_t i = 1; i < data.mips.size(); ++i) {
            Pixels p;
            if (!decode_texture_mip(data.mips[i], data.format, &p.rgba, &error)) break;
            p.w = data.mips[i].width, p.h = data.mips[i].height;
            out.smaller.push_back(std::move(p));
        }
    } else {
        std::fprintf(stderr, "texture\t%s\t%s\n", object->path().c_str(), error.c_str());
    }
    return out;
}

float linear(uint8_t texel);
// Its one channel is the opacity of a plain colour.
Pixels as_opacity(Pixels p) {
    for (size_t i = 0; i + 3 < p.rgba.size(); i += 4) {
        p.rgba[i + 3] = p.plain ? p.rgba[i] : uint8_t(linear(p.rgba[i]) * 255.f + .5f);
        p.rgba[i] = p.rgba[i + 1] = p.rgba[i + 2] = 255;
    }
    return p;
}

// Every picture of the interface is sRGB: no package says otherwise, and that is what a Texture is by default.
float linear(uint8_t texel) {
    static const auto table = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const float v = float(i) / 255.f;
            t[size_t(i)] = v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table[texel];
}
// Bilinear, the edge repeated. `raw`: as the console reads the texel, without the step to linear.
void sample(const Pixels& p, float u, float v, float* out, bool raw = false) {
    const float x = u * float(p.w) - .5f, y = v * float(p.h) - .5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - float(x0), fy = y - float(y0);
    for (int c = 0; c < 4; ++c) out[c] = 0.f;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            const auto* t = &p.rgba[4 * size_t(std::clamp(y0 + j, 0, p.h - 1) * p.w + std::clamp(x0 + i, 0, p.w - 1))];
            const float part = (i ? fx : 1.f - fx) * (j ? fy : 1.f - fy);
            for (int c = 0; c < 4; ++c) out[c] += part * (c < 3 && !raw ? linear(t[c]) : float(t[c]) / 255.f);
        }
}

// One channel of a mask: repeated, or clamped across, between two of its sizes.
float mask(const Pixels& p, const float* at, float level, int channel) {
    const auto one = [&](const Pixels& q) {
        const float x = at[0] * float(q.w) - .5f, y = at[1] * float(q.h) - .5f;
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const float fx = x - float(x0), fy = y - float(y0);
        const auto wrap = [](int v, int n) { return (v % n + n) % n; };
        float out = 0.f;
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
                const int across = p.clamp ? std::clamp(x0 + i, 0, q.w - 1) : wrap(x0 + i, q.w);
                const uint8_t texel = q.rgba[4 * size_t(wrap(y0 + j, q.h) * q.w + across) + size_t(channel)];
                const float v = p.plain ? float(texel) / 255.f : linear(texel);
                out += v * (i ? fx : 1.f - fx) * (j ? fy : 1.f - fy);
            }
        return out;
    };
    const float top = std::clamp(level, 0.f, float(p.smaller.size()));
    const int low = int(top);
    const auto size = [&](int i) -> const Pixels& { return i ? p.smaller[size_t(i - 1)] : p; };
    const float a = one(size(low));
    return top > float(low) ? a + (one(size(low + 1)) - a) * (top - float(low)) : a;
}

// The masks of the columns, by the parameters of the texture nodes of the material.
struct Masks {
    Pixels timeline, left, right, shadow;
    bool ready = false;
};
Masks read_masks(const Object* material, TextureCacheSet& caches) {
    Masks out;
    while (material && std::string(names().str(material->cls->name)) != "Material")
        material = apt::property(material, "Parent").object();
    const auto nodes = apt::property(material, "Expressions");
    for (int32_t i = 0; nodes.data && i < nodes.array().num; ++i) {
        auto* texture = nodes.element(i).object() ? apt::property(nodes.element(i).object(), "Texture").object() : nullptr;
        if (!texture) continue;
        const std::string name = names().str(texture->name);
        for (const auto& [key, to] : {std::pair<const char*, Pixels*>{"T_StickMovementTimeline_01", &out.timeline},
                                      {"T_StickMaskLeft_01", &out.left}, {"T_StickMaskRight_01", &out.right},
                                      {"T_StickMaskRightShadow_01", &out.shadow}})
            if (name == key && !to->w) *to = read(const_cast<Object*>(texture), caches);
    }
    out.ready = out.timeline.w > 0 && out.left.w > 0 && out.right.w > 0 && out.shadow.w > 0;
    if (!out.ready) std::fprintf(stderr, "texture\tthe masks of the columns\tnot read\n");
    return out;
}

// A picture as it lies in the memory of the console.
Pixels read(const vita::MeUiGxm& gxm, const vita::MeUiGxm::Loaded& at) {
    Pixels out;
    const auto& p = gxm.pack()[size_t(at.source)];
    std::string error;
    if (!ui::picture_rows(p, gxm.texels(at), &out.rgba, &error)) std::fprintf(stderr, "texture\t%s\t%s\n", gxm.pack().name(size_t(at.source)), error.c_str());
    out.w = p.width, out.h = p.height;
    out.clamp = p.clamp & 1, out.plain = p.linear;
    return out;
}

}  // namespace

bool write_ui_picture(const ui::DrawList& list, float fade, int width, int height, const std::string& game, const std::string& file,
                      const Linker* linker) {
    packages = linker;
    // The letters of a language that has its own, as the console takes them (tools/me_cook_menus.cpp).
    const auto of_language = [](const std::string& file) {
        const char* language = std::getenv("ME_LANGUAGE");
        const auto own = file.substr(0, file.size() - 4) + "_" + (language ? language : "") + ".upk";
        return language && std::filesystem::exists(own) ? own : file;
    };
    TextureCacheSet caches(game + "/TdGame/CookedPC", TexturePlatform::GogPC);
    std::error_code ignored;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(game + "/TdGame/CookedPC/UI", ignored))
        if (entry.path().extension() == ".upk") caches.add_pc_owner(entry.path().stem().string(), of_language(entry.path().string()));
    if (const auto base = game + "/TdGame/CookedPC/EngineResources.upk"; std::filesystem::exists(base)) caches.add_pc_owner("EngineResources", base);
    std::map<const Object*, Pixels> textures;
    Masks masks;
    const char* clock = std::getenv("ME_TIME");
    const char* shade = std::getenv("ME_GROUND");  // what is behind the page, 0..1
    const float ground = shade ? float(std::atof(shade)) : .25f;
    std::vector<float> image(size_t(width * height) * 3, ground);
    const auto clear = [&] {
        std::fill(image.begin(), image.end(), ground);
        const char* back = std::getenv("ME_BACK");  // a picture of the game, P6 of the same size
        if (!back) return;
        std::ifstream in(back, std::ios::binary);
        std::string kind;
        int w = 0, h = 0, most = 0;
        in >> kind >> w >> h >> most;
        in.get();
        std::vector<char> data(image.size());
        if (kind != "P6" || w != width || h != height || !in.read(data.data(), std::streamsize(data.size()))) std::fprintf(stderr, "ME_BACK cannot be used\n");
        else for (size_t i = 0; i < data.size(); ++i) image[i] = float(uint8_t(data[i])) / 255.f;
    };
    const auto veil = [&] {  // shaders/ui_veil_f.cg
        const float times[3] = {.3f, .3f, .7f}, plus[3] = {.65f, .7f, 1.f};
        for (size_t i = 0; i < image.size(); i += 3) {
            auto* c = &image[i];
            const float y = c[0] * .426f + c[1] * .974f + c[2] * .482f;
            for (int k = 0; k < 3; ++k) c[k] = std::round(std::clamp((c[k] + (y - c[k]) * .4f) * times[k] + plus[k], 0.f, 1.f) * 255.f) / 255.f;
        }
    };
    clear();
    if (std::getenv("ME_VEIL")) veil();
    // stored: the colour of the vertices of the console; given: its texture; column: its masks and its numbers
    struct ColumnDraw { const Pixels* masks[3]; const ui::ColumnUniforms* uniforms; };
    const auto draw = [&](const ui::Quad& q, const uint8_t* stored, const Pixels* given = nullptr, const ColumnDraw* column = nullptr) {
        const Pixels* texture = nullptr;
        if (q.column >= 0 && !column && !masks.ready) masks = read_masks(q.texture, caches);
        if (given) texture = given;
        else if (q.texture && q.column < 0) {
            auto [it, fresh] = textures.try_emplace(q.texture);
            if (fresh) it->second = q.opacity ? as_opacity(read(q.texture, caches)) : read(q.texture, caches);
            texture = &it->second;
            if (texture->w < 0) return;
        }
        // A pixel belongs to a rectangle when its middle is inside. Only the bar of a time trial lies on its side.
        const auto [left, right] = std::minmax_element(q.x, q.x + 4);
        const auto [top, bottom] = std::minmax_element(q.y, q.y + 4);
        const float w = *right - *left, h = *bottom - *top;
        if (!(w > 0.f) || !(h > 0.f)) return;
        const bool upright = q.x[0] == *left && q.y[0] == *top && q.y[1] == *top;
        const float across[2] = {q.x[1] - q.x[0], q.y[1] - q.y[0]}, down[2] = {q.x[3] - q.x[0], q.y[3] - q.y[0]};
        const float area = across[0] * down[1] - across[1] * down[0];
        if (!upright && area == 0.f) return;
        const int x0 = std::max(0, int(std::ceil(*left - .5f))), x1 = std::min(width, int(std::ceil(*right - .5f)));
        const int y0 = std::max(0, int(std::ceil(*top - .5f))), y1 = std::min(height, int(std::ceil(*bottom - .5f)));
        if (column) {  // shaders/ui_column_f.cg, step by step
            const auto& c = *column->uniforms;
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const float u = q.u0 + (q.u1 - q.u0) * (float(x) + .5f - q.x[0]) / w, v = q.v0 + (q.v1 - q.v0) * (float(y) + .5f - q.y[0]) / h;
                    const float across = u * 40.f, down = v * .15f;
                    const float l[2] = {across - c.edges[0], down + c.edges[2]}, at[2] = {across - c.edges[1], down + c.edges[3]}, under[2] = {at[0] - .5f, at[1]};
                    const float left = mask(*column->masks[0], l, 0.f, 0), right = mask(*column->masks[1], at, 0.f, 0), shadow = mask(*column->masks[2], under, 0.f, 0);
                    const auto one = [](float f) { return std::clamp(f, 0.f, 1.f); };
                    const float outside = one(one(c.field[0] - v * 512.f) + one(v * 512.f - c.field[1]) + c.field[2]);
                    const float dark[3] = {.1f, .2f, .4f}, a = left * one(right + shadow) * c.field[3];
                    auto* to = &image[3 * size_t(y * width + x)];
                    for (int k = 0; k < 3; ++k) {
                        const float face = c.select[k] + outside * (c.stick[k] - c.select[k]);
                        to[k] = std::round((to[k] * (1.f - a) + one(dark[k] + right * (face - dark[k])) * a) * 255.f) / 255.f;
                    }
                }
            return;
        }
        if (q.column >= 0) {
            if (!masks.ready) return;
            const auto frame = ui::column_frame(list.columns[size_t(q.column)], clock ? float(std::atof(clock)) : 0.f);
            const float line[2] = {frame.timeline, frame.timeline};
            const float move = ui::column_move(frame, mask(masks.timeline, line, 0.f, 1));
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    float left[2], right[2], next[2], pixel[4];
                    const float u = q.u0 + (q.u1 - q.u0) * (float(x) + .5f - q.x[0]) / w;
                    const float v = q.v0 + (q.v1 - q.v0) * (float(y) + .5f - q.y[0]) / h;
                    ui::column_masks(frame, move, u, v, left, right);
                    ui::column_masks(frame, move, u + (q.u1 - q.u0) / w, v, next, pixel);
                    const float level = std::log2(std::max(1e-6f, (next[0] - left[0]) * float(masks.left.w)));
                    const float under[2] = {right[0] - .5f, right[1]};
                    ui::column_pixel(frame, v, mask(masks.left, left, level, 0), mask(masks.right, right, level, 1),
                                     mask(masks.shadow, under, level, 0), pixel);
                    pixel[3] *= fade;
                    auto* to = &image[3 * size_t(y * width + x)];
                    for (int c = 0; c < 3; ++c) to[c] = to[c] * (1.f - pixel[3]) + std::clamp(pixel[c], 0.f, 1.f) * pixel[3];
                }
            return;
        }
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                float t[4] = {1.f, 1.f, 1.f, 1.f};
                const float px = float(x) + .5f - q.x[0], py = float(y) + .5f - q.y[0];
                float u = q.u0 + (q.u1 - q.u0) * px / w, v = q.v0 + (q.v1 - q.v0) * py / h;
                if (!upright) {
                    const float s = (px * down[1] - py * down[0]) / area, r = (py * across[0] - px * across[1]) / area;
                    if (s < 0.f || s >= 1.f || r < 0.f || r >= 1.f) continue;
                    u = q.u0 + (q.u1 - q.u0) * s, v = q.v0 + (q.v1 - q.v0) * r;
                }
                if (texture && texture->w) sample(*texture, u, v, t, stored != nullptr);
                else if (texture)
                    t[1] = 0.f, t[3] = .5f;
                auto* to = &image[3 * size_t(y * width + x)];
                if (stored) {  // tex_vc_v and tex_f, mixed in a frame of 8 bits
                    const float a = t[3] * float(stored[3]) / 255.f * fade;
                    for (int c = 0; c < 3; ++c)
                        to[c] = std::round((to[c] * (1.f - a) + t[c] * float(stored[c]) / 255.f * a) * 255.f) / 255.f;
                    continue;
                }
                const float a = std::clamp(t[3] * q.color[3], 0.f, 1.f) * fade;
                // 0x01047e30: a picture goes out with the gamma of the display, 2.2, and is mixed as it is then.
                for (int c = 0; c < 3; ++c)
                    to[c] = to[c] * (1.f - a) + std::pow(std::clamp(t[c] * q.color[c], 0.f, 1.f), 1.f / 2.2f) * a;
            }
    };
    for (const auto& q : list.quads) draw(q, nullptr);
    if (std::getenv("ME_BATCHES")) {  // the picture again, from what the renderer of the console gets
        const auto pc = image;
        clear();
        ui::UiBatches ready;
        size_t draws = 0, quads = 0;
        const auto put = [&](const ui::UiVertex* v, const Object* texture, int column, const Pixels* given, const ColumnDraw* masks_of) {
            ui::Quad q;
            q.texture = const_cast<Object*>(texture), q.column = int16_t(column);
            for (int k = 0; k < 4; ++k) q.x[k] = v[k].x, q.y[k] = v[k].y;
            q.u0 = v[0].u, q.v0 = v[0].v, q.u1 = v[2].u, q.v1 = v[2].v;
            draw(q, v->color, given, masks_of);
        };
        if (const char* pack = std::getenv("ME_PACK")) {  // all of it: the pack of the converter, the memory and the stream of the console
            vita::MeUiGxm gxm;
            if (const char* limit = std::getenv("ME_VIDEO")) gxm.set_video_limit(size_t(std::atol(limit)));
            if (!gxm.init(pack)) return std::fprintf(stderr, "%s\n", gxm.error().c_str()), false;
            gxm.stage(list, {float(width), float(height), clock ? float(std::atof(clock)) : 0.f, std::getenv("ME_VEIL") != nullptr, fade});
            if (!gxm.flush()) return std::fprintf(stderr, "the interface was not put in place\n"), false;
            if (gxm.veil()) veil();
            std::vector<Pixels> pictures;
            for (const auto& p : gxm.loaded()) {
                pictures.push_back(p.slab < 0 ? Pixels{} : p.opacity ? as_opacity(read(gxm, p)) : read(gxm, p));
                std::fprintf(stderr, "picture\t%s\t%d\t%u\n", p.texture->path().c_str(), p.slab, p.source >= 0 ? gxm.pack()[size_t(p.source)].bytes : 0u);
            }
            static const Pixels white{1, 1, {255, 255, 255, 255}, false, false, {}};
            for (const auto& d : gxm.draws()) {
                ColumnDraw masks_of{};
                if (d.column >= 0) {
                    const auto& c = gxm.columns()[size_t(d.column)];
                    for (int i = 0; i < 3; ++i) masks_of.masks[i] = &pictures[size_t(c.masks[i])];
                    masks_of.uniforms = &c.uniforms;
                }
                for (uint32_t i = 0; i < d.quads; ++i)
                    put(gxm.vertices() + size_t(d.first + i) * 4, nullptr, d.column, d.picture < 0 ? &white : &pictures[size_t(d.picture)],
                        d.column >= 0 ? &masks_of : nullptr);
            }
            const auto& n = gxm.counts();
            draws = n.draws, quads = n.quads;
            std::fprintf(stderr, "console\t%zu draws, %zu rectangles, %zu left out, %zu B video, %zu B main, %zu B of vertices, %zu reads of %zu B\n",
                         n.draws, n.quads, n.left_out, n.video_bytes, n.main_bytes, n.vertex_bytes, n.reads, n.read_bytes);
        } else {
            ready.build(list, float(width), float(height));
            draws = ready.batches.size(), quads = ready.vertices.size() / 4;
            for (const auto& batch : ready.batches)
                for (uint32_t i = 0; i < batch.quads; ++i)
                    put(&ready.vertices[size_t(batch.first + i) * 4], batch.texture, batch.column, nullptr, nullptr);
        }
        double sum = 0;
        float most = 0.f;
        size_t far = 0;
        for (size_t i = 0; i < image.size(); ++i) {
            const float d = std::fabs(std::clamp(image[i], 0.f, 1.f) - std::clamp(pc[i], 0.f, 1.f)) * 255.f;
            sum += d, most = std::max(most, d), far += d > 4.f;
        }
        std::fprintf(stderr, "batches\t%zu draws, %zu rectangles\tdifference with the rule of the PC: mean %.3f, most %.1f of 255, %.3f %% over 4\n",
                     draws, quads, sum / double(image.size()), most, 100. * double(far) / double(image.size()));
    }
    std::ofstream out(file, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (const float v : image) out.put(char(uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255.f))));
    return bool(out);
}

bool write_ui_texts(ui::Runtime& runtime, const std::string& file) {
    std::ofstream out(file);
    const auto list = [](auto from, int n) {
        std::string s = "[";
        char word[40];
        for (int i = 0; i < n; ++i) std::snprintf(word, sizeof word, i ? ",%.9g" : "%.9g", double(from[i])), s += word;
        return s + "]";
    };
    const auto text = [](const std::u16string& t) {
        std::string s = "\"";
        char word[8];
        for (const char16_t c : t) std::snprintf(word, sizeof word, "\\u%04x", unsigned(c)), s += word;
        return s + "\"";
    };
    const auto name = [](const Object* o) { return "\"" + (o ? names().str(o->name) : std::string()) + "\""; };
    for (auto& [object, state] : ui::drawn(runtime).strings) {
        auto* component = const_cast<Object*>(object);
        ui::StringPlan p;
        if (state.waiting || state.source.empty() || !ui::plan_string(runtime, component, p)) continue;
        const auto& at = p.place;
        const auto& s = p.style;
        const float least[] = {at.least_width, at.least_height, at.clamp, s.auto_scale_minimum}, size[] = {state.extent.w, state.extent.h};
        const int rules[] = {s.clip, s.clip_align, s.auto_scale, at.auto_width | at.auto_height << 1, at.resolved, p.whole};
        out << "{\"widget\":" << name(component->outer) << ",\"font\":" << name(s.font) << ",\"view\":" << list(at.viewport, 2)
            << ",\"edges\":" << list(at.edges, 4) << ",\"docked\":" << list(at.docked, 4) << ",\"padding\":" << list(at.padding, 2)
            << ",\"least\":" << list(least, 4) << ",\"rules\":" << list(rules, 6) << ",\"align\":" << list(s.align, 2)
            << ",\"scale\":" << list(s.text_scale, 2) << ",\"box\":" << list(&state.box.x, 4) << ",\"size\":" << list(size, 2)
            << ",\"origin\":" << list(&p.box.x, 4) << ",\"shadow\":" << name(p.shadow ? p.shadow_style.font : nullptr)
            << ",\"parts\":" << list(p.parts, 2) << ",\"under\":" << list(&p.under.x, 2) << ",\"nodes\":[";
        for (size_t i = 0; i < state.source.size(); ++i) {
            const auto& n = state.source[i];
            out << (i ? "," : "") << "{\"font\":" << name(state.looks[i].font) << ",\"spacing\":" << list(n.style.spacing, 2)
                << ",\"align\":" << list(n.style.align, 2) << ",\"end\":" << int(n.style.clip_align)
                << ",\"picture\":" << n.picture << ",\"text\":" << text(n.text) << "}";
        }
        out << "],\"runs\":[";
        std::vector<ui::TextRun> runs;
        ui::place(p.rules, p.box, state.nodes, runs);
        for (size_t i = 0; i < runs.size(); ++i) {
            const float corner[] = {runs[i].x, runs[i].y};
            out << (i ? "," : "") << "{\"at\":" << list(corner, 2) << ",\"text\":" << text(runs[i].node->text) << ",\"glyphs\":[";
            const auto* font = ui::load_font(runtime, state.looks[size_t(runs[i].node->source)].font);
            std::vector<ui::Glyph> glyphs;
            ui::TextMetrics m;
            m.font = font ? &font->font : nullptr;
            std::copy_n(runs[i].node->scale, 2, m.scale);
            std::copy_n(runs[i].node->style.spacing, 2, m.spacing);
            m.height = p.box.height;
            if (font && !runs[i].node->picture) ui::draw_text(m, runs[i].x, runs[i].y, runs[i].node->text, p.whole, glyphs);
            for (size_t k = 0; k < glyphs.size(); ++k) {
                const float q[] = {glyphs[k].x, glyphs[k].y, glyphs[k].x + glyphs[k].w, glyphs[k].y + glyphs[k].h};
                out << (k ? "," : "") << list(q, 4);
            }
            out << "],\"scale\":" << list(runs[i].node->scale, 2) << "}";
        }
        out << "]}\n";
    }
    return bool(out);
}

}  // namespace amr
