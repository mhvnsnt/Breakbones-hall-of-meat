#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/gxm_swizzle.h"
#include "core/linker.h"
#include "core/material.h"
#include "core/me_material_params.h"
#include "core/me_runner_vision.h"
#include "core/texture.h"
#include "vita/scene_file.h"
#include "vita/scene_worn.h"
#include "vita/texture_layout.h"

namespace amr::vita {

// Tutorial_LW and Edge_Pt1_Spt use the same unlit mesh section. Both
// TextureSamples read T_AirlinerTrail_A. Neither supplies diffuse colour.
// Evaluate the two opacity pins into a linear U8_R111 view (white, alpha)
// so the existing straight-alpha pass can draw both moving actors.
class MeAirlinerTrail {
public:
    static constexpr unsigned width = 64, height = 256;
    static bool matches(const SceneMaterial& m) {
        return m.flags == kMaterialTranslucent &&
               m.name == "VH_BackdropVehicles.Airliner_01.M_AirlinerTrail";
    }

    // Both VTP and loose VTX1 uploads contain swizzled BC1 blocks. Read
    // them once, leaving the shared source and other descriptors untouched.
    bool prepare(const uint8_t* src, size_t size, int levels, bool srgb) {
        if (!src || levels < 1 || levels > 9) return false;
        // Direct uploads align only the chain. VTP aligns every level separately.
        size_t payload = 0;
        for (int l = 0; l < levels; ++l) {
            const unsigned bw = ((width >> l) + 3) / 4;
            const unsigned bh = ((height >> l) + 3) / 4;
            payload += (bw ? bw : 1u) * bh * 8;
        }
        const bool tight = size == texture_chain_bytes(payload);
        uint8_t linear[256];
        for (int i = 0; i < 256; ++i)
            linear[i] = srgb ? uint8_t(std::lround(255 * std::pow(i / 255., 2.2))) : uint8_t(i);
        mips_.clear();
        bytes_ = 0;
        for (int l = 0; l < levels; ++l) {
            const unsigned w = std::max(1u, width >> l), h = height >> l;
            const unsigned bw = (w + 3) / 4, bh = (h + 3) / 4;
            const unsigned length = bw * bh * 8;
            if (size < length) return false;
            TextureMip mip;
            mip.width = int(w);
            mip.height = int(h);
            mip.data.resize(length);
            for (unsigned i = 0; i < bw * bh; ++i) {
                uint32_t x, y;
                if (!gxm_swizzle_element(i, bw, bh, &x, &y)) return false;
                std::memcpy(mip.data.data() + (y * bw + x) * 8, src + i * 8, 8);
            }
            std::vector<uint8_t> rgba;
            std::string error;
            if (!decode_texture_mip(mip, TextureFormat::DXT1, &rgba, &error)) return false;
            auto& out = mips_.emplace_back();
            out.w = w;
            out.h = h;
            out.red.resize(w * h);
            out.green.resize(w * h);
            for (unsigned i = 0; i < w * h; ++i) {
                out.red[i] = linear[rgba[i * 4]];
                out.green[i] = linear[rgba[i * 4 + 1]];
            }
            bytes_ += out.pitch() * h;
            if (l + 1 < levels) {
                const size_t stride = texture_mip_stride(length, tight);
                if (size < stride) return false;
                src += stride;
                size -= stride;
            }
        }
        return true;
    }

    size_t bytes() const { return bytes_; }

    // Panner SpeedY = 0.1. Interpolate the wrapped R rows in linear
    // space before multiplying by stationary G. No per-frame allocations.
    void update(uint8_t* dst, uint64_t time_us) const {
        const auto phase = unsigned(time_us % 10000000);
        for (const auto& m : mips_) {
            const unsigned offset = unsigned(uint64_t(phase) * m.h * 256 / 10000000);
            const unsigned f = offset & 255;
            for (unsigned y = 0; y < m.h; ++y) {
                const unsigned row = y + (offset >> 8);
                const auto* a = m.red.data() + (row & (m.h - 1)) * m.w;
                const auto* b = m.red.data() + ((row + 1) & (m.h - 1)) * m.w;
                const auto* g = m.green.data() + y * m.w;
                for (unsigned x = 0; x < m.w; ++x) {
                    const unsigned red = a[x] * (256 - f) + b[x] * f;
                    dst[x] = uint8_t((red * g[x] + 255 * 128) / (255 * 256));
                }
                dst += m.pitch();
            }
        }
    }

private:
    struct Masks {
        unsigned w, h;
        unsigned pitch() const { return std::max(8u, w); }  // GXM linear row alignment
        std::vector<uint8_t> red, green;
    };
    std::vector<Masks> mips_;
    size_t bytes_ = 0;
};

// Keep the diffuse slot (including the white fallback) independent of the
// authored opacity. The existing straight-alpha shader accepts it in uTint.a.
inline void apply_me_opacity(SceneMaterial& m, Object* source) {
    if (!(m.flags & kMaterialTranslucent) || (m.flags & kMaterialConstantOpacity)) return;
    if (const auto alpha = me_constant_opacity(source))
        m.flags |= kMaterialConstantOpacity | (uint32_t(*alpha * 255.f + .5f) << 8);
}

inline void apply_me_runner_lighting(SceneMaterial& m, const MaterialInfo& info) {
    const auto light = me_runner_lighting(info);
    auto hundredths = [](float x) -> uint32_t {
        if (!(x > 0.f && x <= 2.55f)) return 0;
        const uint32_t encoded = uint32_t(x * 100.f + .5f);
        return std::abs(float(encoded) / 100.f - x) < .00001f ? encoded : 0;
    };
    if (light.gain != 1.f) m.flags |= hundredths(light.gain) << 16;
    if (m.flags & kMaterialRunnerVision) m.flags |= hundredths(light.emission) << 24;
}

// Older VSC1 packs have the material path but no literal. The live PC graph
// retains the reflected pins after the package streams have been released.
inline void restore_me_opacity(SceneData& scene, Linker& linker) {
    for (auto& m : scene.materials)
        if ((m.flags & kMaterialTranslucent) && !(m.flags & kMaterialConstantOpacity))
            apply_me_opacity(m, linker.find(m.name));
}

// Material indices survive batching and LOD selection when the scene
// uses distinct materials. A stream transition invalidates only the
// gameplay indices. Nothing on the rendering thread dereferences actors.
class MeRunnerMaterials {
public:
    explicit MeRunnerMaterials(const SceneData& scene) {
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            const auto& m = scene.materials[i];
            if (!m.runner_actor.empty()) bindings_.push_back({m.runner_actor, i, -1});
        }
    }

    template<class Publish>
    void capture(const MeRunnerVision& vision, Publish publish) {
        if (revision_ != vision.revision()) {
            for (auto& b : bindings_) b.slot = vision.find(b.actor);
            revision_ = vision.revision();
        }
        for (const auto& b : bindings_) publish(b.material, vision.strength(b.slot));
    }

private:
    struct Binding { std::string actor; size_t material; int slot; };
    std::vector<Binding> bindings_;
    uint64_t revision_ = 0;
};

// A look of a material other than the one it was authored with. The scene has it as a material that
// no draw uses, under the name "<path>@<slot of the authored look>:LOI,<scalar>=<value>/<authored>".
// A surface with a film has ":FILM=<name of the film file>", and one whose picture changes with the time ":TIME=<start>/<turn>".
// The part of a surface that a mirror gives has ":MIRROR=<amr::me::Mirror>": its image is what the picture is multiplied by.
// ":MIRROR=UNDER" is the surface itself while the picture shows, without the grey that stands for its highlights otherwise.
// With TINT it is no look: the authored image is multiplied by each scalar and its <value>, for the red, green and blue.
// OPACITY names a unit parameter multiplying the sampled alpha. It carries no texture.
struct MeMaterialLook {
    struct Scalar { std::string name; float value, authored; };
    std::vector<Scalar> scalars;
    bool runner = false, tint = false;
    std::string film, mirror, opacity;
    float fade = 0;  // amplitude of the clamped cosine between four successive pictures
    float from = 0, turn = 0;  // seconds: shows from `from` on, in each turn

    std::string name(const std::string& path, size_t slot) const {
        std::string out = path + '@' + std::to_string(slot) + ':';
        if (runner) out += "LOI,";
        if (!film.empty()) out += "FILM=" + film + ',';
        if (!mirror.empty()) out += "MIRROR=" + mirror + ',';
        if (turn > 0) {
            char text[48];
            std::snprintf(text, sizeof text, "TIME=%.9g/%.9g,", from, turn);
            out += text;
        }
        if (fade > 0) {
            char text[32];
            std::snprintf(text, sizeof text, "FADE=%.9g,", fade);
            out += text;
        }
        if (!opacity.empty()) out += "OPACITY=" + opacity + ',';
        if (tint) out += "TINT,";
        for (const auto& s : scalars) {
            char text[48];
            std::snprintf(text, sizeof text, "=%.9g/%.9g,", s.value, s.authored);
            out += s.name + text;
        }
        out.pop_back();
        return out;
    }
    bool parse(const std::string& name, std::string* path, size_t* slot) {
        const auto at = name.rfind('@'), colon = name.find(':', at);
        if (at == std::string::npos || colon == std::string::npos) return false;
        *path = name.substr(0, at);
        *slot = size_t(std::strtoul(name.c_str() + at + 1, nullptr, 10));
        for (size_t i = colon + 1, end; i < name.size(); i = end + 1) {
            end = std::min(name.find(',', i), name.size());
            const auto part = name.substr(i, end - i);
            // Parameter names such as OFF/ON can contain a slash.
            const auto equal = part.find('='), slash = part.find('/', equal);
            if (part == "LOI") runner = true;
            else if (part.compare(0, 5, "FILM=") == 0) film = part.substr(5);
            else if (part.compare(0, 7, "MIRROR=") == 0) mirror = part.substr(7);
            else if (part.compare(0, 5, "TIME=") == 0 && slash != std::string::npos) {
                from = std::strtof(part.c_str() + 5, nullptr);
                turn = std::strtof(part.c_str() + slash + 1, nullptr);
            }
            else if (part.compare(0, 5, "FADE=") == 0) fade = std::strtof(part.c_str() + 5, nullptr);
            else if (part.compare(0, 8, "OPACITY=") == 0) opacity = part.substr(8);
            else if (part == "TINT") tint = true;
            else if (equal != std::string::npos && slash != std::string::npos)
                scalars.push_back({part.substr(0, equal), std::strtof(part.c_str() + equal + 1, nullptr),
                                   std::strtof(part.c_str() + slash + 1, nullptr)});
        }
        return true;
    }
};

// Shows the look that is nearest to the live parameters of each material.
class MeMaterialStates {
public:
    explicit MeMaterialStates(const SceneData& scene) : slot_of_(scene.materials.size(), -1) {
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            MeMaterialLook look;
            std::string path;
            size_t base = 0;
            if (!look.parse(scene.materials[i].name, &path, &base) || base >= i ||
                scene.materials[base].name != path || (!look.film.empty() && look.scalars.empty()) || !look.mirror.empty()) continue;
            if (!look.opacity.empty()) {
                const auto flags = scene.materials[base].flags;
                if ((flags & (kMaterialTranslucent | kMaterialConstantOpacity)) == kMaterialTranslucent)
                    opacity_.emplace_back(base, MeMaterialParams::key(WornMaterial::material(path), look.opacity));
                continue;
            }
            if (slot_of_[base] < 0) {
                slot_of_[base] = int(slots_.size());
                slots_.push_back({base, base});
            }
            auto& slot = slots_[size_t(slot_of_[base])];
            if (look.tint && look.scalars.size() != 3) continue;
            auto& live = look.tint ? slot.tint : slot.live;
            if (live.empty()) for (const auto& s : look.scalars)
                live.push_back({MeMaterialParams::key(WornMaterial::material(path), s.name), s.authored, s.authored, s.value});
            if (look.tint) continue;
            slot.paint |= look.runner;
            slot.looks.push_back({i, std::move(look)});
        }
    }

    size_t slots() const { return slots_.size() + opacity_.size(); }  // materials that have looks

    // True when the paint of this material is a look, not a tint.
    bool runner(size_t material, float strength) {
        const int at = material < slot_of_.size() ? slot_of_[material] : -1;
        if (at < 0 || !slots_[size_t(at)].paint) return false;
        slots_[size_t(at)].strength = strength;
        return true;
    }

    // `seconds`: the clock of the level, that the PC gives its materials.
    // publish(material, look), and tint(material, rgb) for a material whose colour a scene moves.
    template<class Publish>
    void capture(const MeMaterialParams& params, double seconds, Publish publish) { capture(params, seconds, publish, [](size_t, const float*) {}); }
    template<class Publish, class Tint>
    void capture(const MeMaterialParams& params, double seconds, Publish publish, Tint tint) {
        capture(params, seconds, publish, tint, [](size_t, size_t, float) {});
    }
    template<class Publish, class Tint, class Blend>
    void capture(const MeMaterialParams& params, double seconds, Publish publish, Tint tint, Blend blend) {
        capture(params, seconds, publish, tint, blend, [](size_t, float) {});
    }
    template<class Publish, class Tint, class Blend, class Opacity>
    void capture(const MeMaterialParams& params, double seconds, Publish publish, Tint tint, Blend blend, Opacity opacity) {
        const bool changed = revision_ != params.revision();
        revision_ = params.revision();
        if (changed) for (const auto& [slot, key] : opacity_) opacity(slot, params.get(key, 1.f));
        for (auto& slot : slots_) {
            if (changed) for (auto& s : slot.live) s.value = params.get(s.key, s.authored);
            if (changed && !slot.tint.empty()) {
                float rgb[3];
                for (int k = 0; k < 3; ++k) rgb[k] = params.get(slot.tint[size_t(k)].key, slot.tint[size_t(k)].authored) * slot.tint[size_t(k)].factor;
                tint(slot.material, rgb);
            }
            // Match live inputs before consulting the clock. In particular a
            // powered-off screen must never choose a frame from its on cycle.
            const float paint = slot.strength >= .5f;
            float least = paint;
            for (const auto& s : slot.live) least += std::abs(s.value - s.authored);
            size_t shown = slot.material;
            const MeMaterialLook* selected = nullptr;
            float begun = -1, phase = 0;
            for (const auto& [material, look] : slot.looks) {
                if (look.scalars.size() != slot.live.size()) continue;
                float off = std::abs(paint - float(look.runner));
                for (size_t k = 0; k < slot.live.size(); ++k)
                    off += std::abs(slot.live[k].value - look.scalars[k].value);
                if (off > least) continue;
                const float now = look.turn > 0 ? float(std::fmod(std::max(seconds, 0.), double(look.turn))) : 0;
                if (look.from > now) continue;
                if (off == least) {
                    if (!look.turn || look.from <= begun) continue;
                    bool same = look.runner == (selected && selected->runner);
                    for (size_t k = 0; same && k < slot.live.size(); ++k)
                        same = look.scalars[k].value == (selected ? selected->scalars[k].value : slot.live[k].authored);
                    if (!same) continue;
                }
                least = off;
                shown = material;
                selected = &look;
                begun = look.from;
                phase = now;
            }
            if (selected && selected->fade > 0) {
                const float angle = (phase - begun) * (12.566370614359f / selected->turn);
                const float t = std::clamp(.5f - selected->fade * std::cos(angle), 0.f, 1.f);
                const int next = (int(std::round(begun * 4 / selected->turn)) + 1) % 4;
                for (const auto& [material, look] : slot.looks) {
                    if (look.turn != selected->turn || look.fade != selected->fade ||
                        int(std::round(look.from * 4 / look.turn)) != next ||
                        look.scalars.size() != slot.live.size() || look.runner != selected->runner) continue;
                    bool same = true;
                    for (size_t k = 0; k < slot.live.size(); ++k)
                        same &= look.scalars[k].value == selected->scalars[k].value;
                    if (same) { blend(shown, material, t); break; }
                }
            }
            if (shown != slot.shown) publish(slot.material, shown);
            slot.shown = shown;
        }
    }

private:
    struct Live { std::string key; float value, authored, factor; };
    struct Slot {
        size_t material, shown;
        float strength = 0;
        bool paint = false;
        std::vector<Live> live, tint;
        std::vector<std::pair<size_t, MeMaterialLook>> looks;
    };
    std::vector<std::pair<size_t, std::string>> opacity_;
    std::vector<int> slot_of_;
    std::vector<Slot> slots_;
    uint64_t revision_ = 0;
};

// Shows, of the draws of a surface whose material Kismet changes, the ones with the material that it wears now.
class MeWornMaterials {
public:
    explicit MeWornMaterials(const SceneData& scene) {
        std::map<std::string, size_t> places;
        WornMaterial worn;
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            if (!worn.parse(scene.materials[i].name)) continue;
            const auto [it, fresh] = places.emplace(worn.where, surfaces_.size());
            if (fresh) surfaces_.push_back({worn.where, {}});
            surfaces_[it->second].materials.push_back({i, worn.asked});
        }
    }

    size_t surfaces() const { return surfaces_.size(); }

    // publish(material, on). A material that the cook did not know leaves the one of the level on.
    template<class Publish>
    void capture(const MeMaterialParams& params, Publish publish) {
        if (revision_ == params.revision()) return;
        revision_ = params.revision();
        for (const auto& s : surfaces_) {
            const auto* asked = params.worn(s.where);
            const bool known = asked && std::any_of(s.materials.begin(), s.materials.end(),
                                                    [&](const auto& m) { return m.second == *asked; });
            for (const auto& [material, name] : s.materials) publish(material, known ? name == *asked : name.empty());
        }
    }

private:
    struct Surface {
        std::string where;
        std::vector<std::pair<size_t, std::string>> materials;
    };
    std::vector<Surface> surfaces_;
    uint64_t revision_ = 0;
};

}  // namespace amr::vita
