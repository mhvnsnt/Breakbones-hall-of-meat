#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace amr {

struct Object;

// Parameters that Kismet or script set on a material instance, by the
// path of the instance, and the materials that they put on a mesh of a level.
// Renderers copy values, never VM pointers.
class MeMaterialParams {
public:
    // Parameter names have no case.
    static std::string key(const std::string& material, std::string parameter) {
        for (auto& c : parameter) if (c >= 'A' && c <= 'Z') c = char(c + 32);
        return material + ':' + parameter;
    }
    void set(const std::string& material, const std::string& parameter, float value) {
        auto [it, fresh] = values_.emplace(key(material, parameter), value);
        if (!fresh && it->second == value) return;
        it->second = value;
        ++revision_;
    }
    // A colour is three scalars: "<parameter>.r", ".g" and ".b".
    void set_colour(const std::string& material, const std::string& parameter, const float* rgb) {
        for (int k = 0; k < 3; ++k) set(material, parameter + '.' + "rgb"[k], rgb[k]);
    }
    float get(const std::string& full_key, float fallback) const {
        const auto it = values_.find(full_key);
        return it == values_.end() ? fallback : it->second;
    }
    // A section of a mesh, by "<level>|<component>|<section>", wears `material` ("None" for no material).
    void wear(Object* component, const std::string& where, const std::string& material) {
        auto& now = worn_[where];
        if (now.component == component && now.material == material) return;
        now = {component, material};
        ++revision_;
    }
    // Null when the section still has the material of its level.
    const std::string* worn(const std::string& where) const {
        const auto it = worn_.find(where);
        return it == worn_.end() ? nullptr : &it->second.material;
    }
    // A level that comes back has its own materials again.
    template<class Objects> void remove(const Objects& removed) {
        for (auto it = worn_.begin(); it != worn_.end();) {
            if (!removed.count(it->second.component)) { ++it; continue; }
            it = worn_.erase(it);
            ++revision_;
        }
    }
    uint64_t revision() const { return revision_; }

private:
    struct Worn { Object* component = nullptr; std::string material; };
    std::unordered_map<std::string, float> values_;
    std::unordered_map<std::string, Worn> worn_;
    uint64_t revision_ = 1;
};

}  // namespace amr
