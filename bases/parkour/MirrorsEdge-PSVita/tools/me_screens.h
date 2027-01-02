#pragma once
// The surfaces that move by themselves: a television with a film (class TextureMovie), a screen that changes its picture with the
// time. The cook evaluates the material for each picture. docs/engine/rule-films-on-surfaces.md

#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>

#include "core/screen_film.h"
#include "me_material_states.h"

namespace amr::me {

// The pictures that tools/me_screen_frames.py took out of the packages.
class ScreenFrames {
public:
    struct Film {
        std::ifstream file;
        uint32_t width = 0, height = 0, pictures = 0;
        float rate = 0;
        uint32_t loops = 0, starts = 0;
    };
    std::filesystem::path folder;  // empty: the cook makes no film
    uint32_t at = 0;               // the picture that `picture` gives

    static bool is_movie(const Object* t) { return t && t->cls && apt::type_name(t) == "TextureMovie"; }
    // Null when the folder does not have it.
    Film* find(Object* movie) {
        if (folder.empty() || !is_movie(movie)) return nullptr;
        auto [it, fresh] = films_.try_emplace(movie);
        if (fresh) {
            auto film = std::make_unique<Film>();
            char magic[4];
            film->file.open(folder / (NameTable::lower(movie->path()) + ".frames"), std::ios::binary);
            if (film->file.read(magic, 4) && !std::memcmp(magic, "MSR1", 4) &&
                film->file.read(reinterpret_cast<char*>(&film->width), 24) && film->width && film->height && film->pictures)
                it->second = std::move(film);
        }
        return it->second.get();
    }
    TextureData picture(Object* movie, int limit) {
        auto& film = *find(movie);
        const size_t size = size_t(film.width) * film.height;
        std::vector<uint8_t> rgb(size * 3);
        film.file.clear();
        film.file.seekg(std::streamoff(28 + uint64_t(at) * rgb.size()));
        if (!film.file.read(reinterpret_cast<char*>(rgb.data()), std::streamsize(rgb.size())))
            throw std::runtime_error(movie->path() + ": pictures cut");
        TextureData out;
        out.name = names().str(movie->name);
        out.path = movie->path();
        out.format = TextureFormat::A8R8G8B8;
        out.srgb = true;
        TextureMip mip;
        int half = 1;
        while (limit > 0 && int(std::max(film.width, film.height)) / half > limit) half *= 2;
        mip.width = out.width = int(film.width) / half;
        mip.height = out.height = int(film.height) / half;
        mip.data.resize(size_t(mip.width) * mip.height * 4, 255);
        for (int y = 0; y < mip.height; ++y) for (int x = 0; x < mip.width; ++x) for (int k = 0; k < 3; ++k) {
            unsigned sum = 0;
            for (int j = 0; j < half; ++j) for (int i = 0; i < half; ++i)
                sum += rgb[((size_t(y) * half + j) * film.width + size_t(x) * half + i) * 3 + k];
            mip.data[(size_t(y) * mip.width + x) * 4 + 2 - k] = uint8_t((sum + half * half / 2) / (half * half));
        }
        out.mips.push_back(std::move(mip));
        return out;
    }

private:
    std::map<Object*, std::unique_ptr<Film>> films_;
};

// The two sign switches choose pairs of pictures. All four lerps use
// saturate(.5 + amplitude*cos(2*pi*Time*speed/period)). The slow cosine
// takes two periods, so quarter-turn samples are the four pure images.
inline void screen_crossfades(Object* obj, MaterialBlend blend, const graph::Program& base,
                              const graph::Settings& from, std::vector<MaterialState>& states) {
    if (!base.timed || base.film || states.empty() || blend != MaterialBlend::Opaque || base.color < 0 || base.color != base.emission) return;
    const auto pin = diffuse::Inputs::pin;
    const auto number = [](Object* node, const char* field) { return apt::property(node,field).as<float>(PropKind::Float); };
    const auto kind = [](Object* node, const char* type) { return node && apt::is_a(node,type); };
    diffuse::Inputs inputs(obj);
    auto* expressions = inputs.base;
    const auto list = apt::property(expressions,"Expressions");
    Object *fast = nullptr, *slow = nullptr, *sine = nullptr, *ramp = nullptr;
    for (int i = 0; i < list.array().num; ++i) {
        auto* e = list.element(i).object();
        if (kind(e,"MaterialExpressionIf")) {
            if (kind(pin(e,"A"),"MaterialExpressionSine")) sine = pin(e,"A");
            if (kind(pin(e,"A"),"MaterialExpressionCosine")) slow = pin(e,"A");
        }
        if (!kind(e,"MaterialExpressionConstantClamp")) continue;
        auto* sum = pin(e,"Input");
        if (!kind(sum,"MaterialExpressionAdd") || number(pin(sum,"B"),"R") != .5f) continue;
        auto* product = pin(sum,"A");
        if (!kind(product,"MaterialExpressionMultiply") || !kind(pin(product,"A"),"MaterialExpressionCosine")) continue;
        fast = pin(product,"A");
        ramp = product;
    }
    if (!fast || !slow || !sine) return;
    auto* clock = pin(fast,"Input");
    if (!kind(clock,"MaterialExpressionMultiply") || pin(slow,"Input") != clock || pin(sine,"Input") != clock ||
        !kind(pin(clock,"A"),"MaterialExpressionTime") || !kind(pin(clock,"B"),"MaterialExpressionScalarParameter")) return;
    const auto speed = NameTable::lower(names().str(apt::property(pin(clock,"B"),"ParameterName").as<Name>(PropKind::Name)));
    const float period = number(slow,"Period"), amplitude = number(pin(ramp,"B"),"R");
    if (!(period > 0 && amplitude >= .707107f) || number(fast,"Period") * 2 != period ||
        number(sine,"Period") * 2 != period || !base.scalars.count(speed)) return;

    std::vector<MaterialState> frames;
    auto authored = states.front().look;
    for (auto& s : authored.scalars) s.value = s.authored;
    const auto bake = [&](vita::MeMaterialLook look) {
        auto settings = from;
        settings.keep_dark = true;
        float rate = base.scalars.at(speed);
        for (const auto& s : look.scalars) {
            settings.scalars[s.name] = s.value;
            if (s.name == speed) rate = s.value;
        }
        if (!(rate > 0)) throw std::runtime_error(obj->path() + ": invalid screen speed");
        look.turn = period / rate;
        look.fade = amplitude;
        for (int j = 0; j < 4; ++j) {
            look.from = look.turn * (.25f * j);
            // Both Ifs cross zero at a quarter boundary. Sample inside
            // the flat part of the clamp, away from their equality epsilon.
            settings.time = look.from + look.turn / 16;
            auto program = graph::Compiler(obj,settings).compile(blend);
            if (!program.complete()) throw std::runtime_error(obj->path() + ": incomplete crossfade");
            frames.push_back({look,std::move(program)});
        }
    };
    bake(authored);
    for (const auto& state : states) bake(state.look);
    states.swap(frames);
}

// The other pictures of a material that changes them with the time, with the second where each begins. `at_zero` is the one of the
// time 0. Empty when it does not come back within 30 s, or has more than `most`.
template<class Load>
std::vector<MaterialState> timed_states(Object* obj, MaterialBlend blend, const graph::Program& at_zero,
                                        const graph::Settings& from, Load load, size_t most = 24) {
    // At each moment the graph reads only the picture that it chooses.
    std::map<Object*, ads::Plane> known;
    const auto compile = [&](float time) {
        auto settings = from;
        settings.time = time;
        return graph::Compiler(obj, settings).compile(blend);
    };
    // What a few places of the surface show.
    using Seen = std::vector<float>;
    const auto look = [&](const graph::Program& p) {
        Seen out;
        std::vector<graph::Vec> reg;
        if (!p.complete()) return out;
        std::vector<ads::Plane> images;
        for (auto* t : p.textures) {
            auto it = known.find(t);
            if (it == known.end()) it = known.emplace(t, ads::Plane(load(t))).first;
            images.push_back(it->second);
        }
        for (int i = 0; i < 64; ++i) {
            graph::Streams uv;
            uv.fill({(i % 8 + .37f) / 8, (i / 8 + .61f) / 8});
            if (!p.evaluate(uv, images, reg)) return Seen{};
            for (const int id : {p.color, p.glow}) if (id >= 0) out.insert(out.end(), reg[id].begin(), reg[id].begin() + 3);
        }
        return out;
    };
    // One picture passes into the next in a part of a second: a few steps of it are pictures too.
    const auto same = [](const Seen& a, const Seen& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) if (std::abs(a[i] - b[i]) > .004f) return false;
        return true;
    };
    constexpr float step = .25f, off = step / 2;  // the middle of a step: a picture never changes there
    constexpr int longest = 120;
    std::vector<Seen> seen;
    for (int i = 0; i < 2 * longest; ++i) {
        seen.push_back(look(compile(off + step * i)));
        if (seen.back().empty()) return {};
    }
    int turn = 0;
    for (int n = 1; n <= longest && !turn; ++n) {
        turn = n;
        for (int i = 0; i + n < int(seen.size()); ++i) if (!same(seen[i], seen[i + n])) { turn = 0; break; }
    }
    std::vector<MaterialState> out;
    if (turn < 2) return out;
    for (int i = 0; i < turn; ++i) {
        if (same(seen[i], i ? seen[i - 1] : look(at_zero))) continue;
        float before = i ? off + step * (i - 1) : 0, after = off + step * i;
        for (int k = 0; k < 12 && i; ++k) {
            const float middle = (before + after) / 2;
            (same(look(compile(middle)), seen[i]) ? after : before) = middle;
        }
        MaterialState state;
        state.look.from = i ? std::round(after * 100) / 100 : 0;
        state.look.turn = turn * step;
        state.program = compile(off + step * i);
        out.push_back(std::move(state));
        if (out.size() > most) return {};
    }
    return out;
}

}  // namespace amr::me
