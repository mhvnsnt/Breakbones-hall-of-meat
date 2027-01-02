// The steps to copy the subobjects of a template, kept for its next copy.
//
// World::instance_template_children finds them by a walk over every reference
// of every new object, with a map from the template's objects to the new ones.
// The walk gives the same steps each time, because they depend on the template
// alone. A list holds them in the order of the walk, with the value that each
// reference and each array length had. One other value in the template, or in
// the new root, and the copy takes the walk again.
#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "objects.h"

namespace amr {

class World;

// Walk for every copy, as before. ME_TEMPLATE_LIST_SLOW=1 on the host,
// template_list_slow.flag on the console.
extern bool template_list_slow;

class TemplateCopies {
public:
    explicit TemplateCopies(World& world) : world_(world) {}

    // Copies the subobjects of `model` into `root`, which holds its values
    // already. False, with nothing done: the caller has to walk.
    bool copy(Object* root, Object* model, const Class* child_class);
    // A level arrived or left: an address can mean another object now.
    void forget() { lists_.clear(); }

    size_t lists() const;
    size_t bytes() const;
    uint64_t used() const { return used_; }        // copies by a list
    uint64_t refused() const { return refused_; }  // a list was there, but a value had changed

private:
    enum Kind : uint32_t {
        Stay,    // keeps `value`, which can be null
        Point,   // `value` becomes the new object `to`
        Outer,   // already names the new outer
        Array,   // `value` elements; what they hold is the next base
        Create,  // the new object number `to`, whose values are the next base
        Finish,  // the new object number `to` has all its references
    };
    struct Step {
        const void* value;
        uint32_t place;  // offset from the base, and the kind in the top three bits
        uint16_t base;
        uint16_t to;
        Kind kind() const { return Kind(place >> 29); }
        uint32_t offset() const { return place & 0x1fffffffu; }
    };
    struct Part {
        Object* model;
        Object* outer;                    // of the model
        uint32_t to;                      // the new outer
        int32_t outer_at, owner_at, archetype_at;  // offsets, -1: the class has none
    };
    struct List {
        bool never = false, made = false;
        uint16_t bases = 0;
        std::vector<Step> steps;
        std::vector<Part> parts;  // 0 is the root
        std::vector<const Object*> archetypes;  // of the root's model, the model first
    };
    struct Key {
        const Object* model;
        const Class* child_class;
        bool operator==(const Key& o) const { return model == o.model && child_class == o.child_class; }
    };
    struct KeyHash {
        size_t operator()(const Key& k) const {
            return (reinterpret_cast<uintptr_t>(k.model) >> 4) * 31 + (reinterpret_cast<uintptr_t>(k.child_class) >> 4);
        }
    };
    struct Builder;
    struct Check;

    bool fits(const List& list, Object* root);
    void run(const List& list, Object* root);

    World& world_;
    uint64_t revision_ = uint64_t(-1);
    bool copies_ = false;  // aim_copies of the lists
    std::unordered_map<Key, List, KeyHash> lists_;
    std::vector<uint8_t*> bases_;
    std::vector<Object*> owners_;  // of each base
    std::vector<Object*> made_;
    uint64_t used_ = 0, refused_ = 0;
};

}  // namespace amr
