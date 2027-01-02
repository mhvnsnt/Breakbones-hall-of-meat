// Unit cases for Engine.SkeletalMeshComponent.FindMorphNode and
// Engine.AnimTree.FindMorphNode: the tree's morph roots are read from the
// AnimTree's own properties (RootMorphNodes, each node's NodeName and the
// NodeConns children of a weight node), the collection order decides between
// duplicates, and both parts of the name are compared.
//
// The cases build the objects they need from the real classes in the user's
// unpacked packages (the tree and the morph nodes are ordinary UObject
// instances, never level content). Without the packages they print SKIP and
// pass.
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/animtree.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"
#include "suite_fixture.h"
#include "test_package_dir.h"

using namespace amr;

namespace {

const char* kDataDir = amrtest::package_data_dir();

bool data_available() {
    std::FILE* f = std::fopen((std::string(kDataDir) + "/Engine.upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool skip_if_no_data() {
    if (data_available()) return false;
    amrtest::skip("%s is not present", kDataDir);
    return true;
}

struct Rig {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    bool ok = false;

    bool load() {
        if (!data_available()) return false;
        const char* packages[] = {"Core", "Engine", "GameFramework", "AliceGame"};
        for (const char* name : packages) {
            std::string error;
            auto p = Package::load_file(std::string(kDataDir) + "/" + name + ".upk", &error);
            if (!p) return false;
            lk.add_package(std::move(p));
        }
        lk.link();
        instantiate_all(lk, &inst);
        vm = std::make_unique<Vm>(lk);
        vm->register_core_natives();
        world = std::make_unique<World>(lk, *vm);
        world->register_natives();
        register_engine_actor_natives(*vm, *world);
        register_anim_natives(*vm, *world);
        ok = true;
        return true;
    }
};

Rig& rig() {
    auto& r = amrtest::suite_fixture<Rig>();
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        r.load();
    }
    return r;
}

// --- caller bytecode (memory layout), as in test_w1_natives.cpp -------------
struct Caller {
    std::vector<uint8_t> code;
    Caller& u8(uint8_t v) { code.push_back(v); return *this; }
    Caller& i32(int32_t v) {
        uint8_t b[4];
        std::memcpy(b, &v, 4);
        code.insert(code.end(), b, b + 4);
        return *this;
    }
    Caller& f32(float v) {
        uint8_t b[4];
        std::memcpy(b, &v, 4);
        code.insert(code.end(), b, b + 4);
        return *this;
    }
    Caller& name(Name n) { u8(EX_NameConst).i32(int32_t(n.index)).i32(n.number); return *this; }
    Caller& float_const(float v) { u8(EX_FloatConst).f32(v); return *this; }
    Caller& end_parms() { u8(EX_EndFunctionParms); return *this; }
};

Function* linker_function(Linker& lk, const char* path) {
    Object* o = lk.find(path);
    return o && o->kind == ObjKind::Function ? static_cast<Function*>(o) : nullptr;
}

Class* linker_class(Linker& lk, const char* path) { return lk.find_class(path); }

// A fresh object of a class, from its class defaults (Vm owns it).
Object* instance(const char* class_path) {
    Rig& r = rig();
    Class* c = linker_class(r.lk, class_path);
    if (!c || c->intrinsic) return nullptr;
    return r.vm->new_object(c, nullptr, names().make("MorphTest"));
}

Property* prop_of(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

Name name_prop(Object* o, const char* name) {
    Name v;
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Name && o->props) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

void set_name_prop(Object* o, const char* name, Name v) {
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Name && o->props) std::memcpy(o->props + p->offset, &v, sizeof v);
}

void set_object_prop(Object* o, const char* name, Object* v) {
    Property* p = prop_of(o, name);
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        std::memcpy(o->props + p->offset, &v, sizeof v);
}

float float_prop(Object* o, const char* name) {
    float v = 0.0f;
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Float && o->props) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

void set_float_prop(Object* o, const char* name, float v) {
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Float && o->props) std::memcpy(o->props + p->offset, &v, 4);
}

int32_t array_length(Object* o, const char* name) {
    Property* p = prop_of(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return -1;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset)->num;
}

// Appends one object to an object-array property.
bool push_object(Object* o, const char* name, Object* value) {
    Property* p = prop_of(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return false;
    Property* inner = prop_inner(p);
    const int32_t stride = prop_element_stride(inner);
    if (!inner || stride <= 0) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    array_resize(*arr, arr->num + 1, stride);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(stride), &value,
                sizeof value);
    return true;
}

// Gives a weight node one connector holding `children`, the layout the editor
// cooks for MorphNodeWeightBase (each connector is a fan-out of child nodes).
bool add_children(Object* node, const std::vector<Object*>& children) {
    Property* conns = prop_of(node, "NodeConns");
    if (!conns || conns->pk != PropKind::Array || !node->props) return false;
    Property* inner = prop_inner(conns);
    Struct* conn = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    if (!conn) return false;
    Property* kids = conn->find_prop(names().make("ChildNodes"));
    if (!kids || kids->pk != PropKind::Array) return false;
    const int32_t stride = prop_element_stride(inner);
    const int32_t kid_stride = prop_element_stride(prop_inner(kids));
    if (stride <= 0 || kid_stride <= 0) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(node->props + conns->offset);
    array_resize(*arr, arr->num + 1, stride);
    uint8_t* element = static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(stride);
    auto* kids_arr = reinterpret_cast<ScriptArray*>(element + kids->offset);
    for (Object* child : children) {
        array_resize(*kids_arr, kids_arr->num + 1, kid_stride);
        std::memcpy(static_cast<uint8_t*>(kids_arr->data) +
                        size_t(kids_arr->num - 1) * size_t(kid_stride),
                    &child, sizeof child);
    }
    return true;
}

// Runs one FindMorphNode call and returns the node it produced (null = None).
Object* find_via(Rig& r, const char* function_path, Object* self, Name wanted) {
    Function* fn = linker_function(r.lk, function_path);
    NativeFn nf = fn ? r.vm->native_of(fn) : nullptr;
    if (!nf) return nullptr;
    Caller c;
    c.name(wanted).end_parms();
    Frame f;
    f.node = fn;
    f.object = self;
    f.code = c.code.data();
    f.code_size = int32_t(c.code.size());
    uint8_t result[sizeof(Object*)] = {};
    nf(*r.vm, f, self, result);
    Object* out = nullptr;
    std::memcpy(&out, result, sizeof out);
    return out;
}

Object* find_on_component(Rig& r, Object* component, Name wanted) {
    return find_via(r, "Engine.SkeletalMeshComponent.FindMorphNode", component, wanted);
}
Object* find_on_tree(Rig& r, Object* tree, Name wanted) {
    return find_via(r, "Engine.AnimTree.FindMorphNode", tree, wanted);
}

// Runs one MorphNodeWeight.SetNodeWeight call; false when the native is not
// registered for that class.
bool set_node_weight(Rig& r, Object* node, float weight) {
    Function* fn = linker_function(r.lk, "Engine.MorphNodeWeight.SetNodeWeight");
    NativeFn nf = fn ? r.vm->native_of(fn) : nullptr;
    if (!nf) return false;
    Caller c;
    c.float_const(weight).end_parms();
    Frame f;
    f.node = fn;
    f.object = node;
    f.code = c.code.data();
    f.code_size = int32_t(c.code.size());
    nf(*r.vm, f, node, nullptr);
    return true;
}

Object* new_tree() { return instance("Engine.AnimTree"); }
Object* new_weight_node(Name node_name) {
    Object* n = instance("Engine.MorphNodeWeight");
    if (n) set_name_prop(n, "NodeName", node_name);
    return n;
}
Object* new_component(Object* tree) {
    Object* c = instance("Engine.SkeletalMeshComponent");
    if (c) set_object_prop(c, "AnimTreeTemplate", tree);
    return c;
}

}  // namespace

// A component with no animation root, and a live root of an incompatible class,
// both yield None.
TEST(morph_node_missing_or_incompatible_root) {
    if (skip_if_no_data() || !rig().ok) return;
    Rig& r = rig();
    const Name wanted = names().make("MorphNodeWeight");

    Object* bare = instance("Engine.SkeletalMeshComponent");
    CHECK(bare != nullptr);
    CHECK(find_on_component(r, bare, wanted) == nullptr);

    Object* tree = new_tree();
    Object* node = new_weight_node(wanted);
    CHECK(tree != nullptr);
    CHECK(node != nullptr);
    CHECK(push_object(tree, "RootMorphNodes", node));
    // The same tree, hung off a component that does resolve it.
    Object* good = new_component(tree);
    CHECK(find_on_component(r, good, wanted) == node);

    // A root that is not an AnimTree: the cast fails.
    Object* other = instance("Engine.AnimNodeSequence");
    CHECK(other != nullptr);
    set_name_prop(other, "NodeName", wanted);
    Object* wrong = new_component(other);
    CHECK(find_on_component(r, wrong, wanted) == nullptr);

    // A live root of an incompatible class wins over the template: no fallback.
    Object* mixed = instance("Engine.SkeletalMeshComponent");
    CHECK(mixed != nullptr);
    set_object_prop(mixed, "Animations", other);
    set_object_prop(mixed, "AnimTreeTemplate", tree);
    CHECK(find_on_component(r, mixed, wanted) == nullptr);
}

// A valid tree with a None request name returns None before any node is read.
TEST(morph_node_none_request_name) {
    if (skip_if_no_data() || !rig().ok) return;
    Rig& r = rig();
    Object* tree = new_tree();
    Object* node = new_weight_node(names().make("MorphNodeWeight"));
    CHECK(tree != nullptr);
    CHECK(node != nullptr);
    CHECK(push_object(tree, "RootMorphNodes", node));
    CHECK(find_on_tree(r, tree, Name{}) == nullptr);
    CHECK(find_on_component(r, new_component(tree), Name{}) == nullptr);
    // The named lookup on the same tree still works.
    CHECK(find_on_tree(r, tree, names().make("MorphNodeWeight")) == node);
}

// Two nodes with the same full name: the first one in traversal order wins,
// where traversal is the node itself then its connector children.
TEST(morph_node_duplicate_name_first_in_traversal) {
    if (skip_if_no_data() || !rig().ok) return;
    Rig& r = rig();
    const Name wanted = names().make("MorphNodeWeight");
    Object* tree = new_tree();
    Object* first = new_weight_node(wanted);
    Object* second = new_weight_node(wanted);
    CHECK(tree && first && second);
    CHECK(push_object(tree, "RootMorphNodes", first));
    CHECK(push_object(tree, "RootMorphNodes", second));
    CHECK(find_on_tree(r, tree, wanted) == first);

    // A child of the first root is collected before the second root, so a
    // duplicate name on the child wins over the later root.
    Object* tree2 = new_tree();
    Object* root = new_weight_node(names().make("OtherWeight"));
    Object* child = new_weight_node(wanted);
    Object* later = new_weight_node(wanted);
    CHECK(tree2 && root && child && later);
    CHECK(add_children(root, {child}));
    CHECK(push_object(tree2, "RootMorphNodes", root));
    CHECK(push_object(tree2, "RootMorphNodes", later));
    CHECK(find_on_tree(r, tree2, wanted) == child);
}

// The instance number is part of the name: a node with the same identity and a
// different number does not match, and the search continues past it.
TEST(morph_node_instance_number) {
    if (skip_if_no_data() || !rig().ok) return;
    Rig& r = rig();
    Name base = names().make("MorphNodeWeight");
    Name numbered = base;
    numbered.number = 2;
    Object* tree = new_tree();
    Object* plain = new_weight_node(base);
    Object* second = new_weight_node(numbered);
    CHECK(tree && plain && second);
    CHECK(push_object(tree, "RootMorphNodes", plain));
    CHECK(push_object(tree, "RootMorphNodes", second));

    CHECK(find_on_tree(r, tree, numbered) == second);
    CHECK(find_on_tree(r, tree, base) == plain);

    Name absent = base;
    absent.number = 7;
    CHECK(find_on_tree(r, tree, absent) == nullptr);

    // Same through the component's tree.
    Object* component = new_component(tree);
    CHECK(find_on_component(r, component, numbered) == second);
    CHECK(find_on_component(r, component, absent) == nullptr);
}

// A valid tree without the requested name yields None, and the call leaves the
// tree and the node weights untouched.
TEST(morph_node_absent_name_and_state_untouched) {
    if (skip_if_no_data() || !rig().ok) return;
    Rig& r = rig();
    Object* tree = new_tree();
    Object* root = new_weight_node(names().make("OtherWeight"));
    Object* child = new_weight_node(names().make("ChildWeight"));
    CHECK(tree && root && child);
    CHECK(add_children(root, {child}));
    CHECK(push_object(tree, "RootMorphNodes", root));
    set_float_prop(child, "NodeWeight", 0.25f);
    const int roots_before = array_length(tree, "RootMorphNodes");
    const int conns_before = array_length(root, "NodeConns");
    const int child_conns_before = array_length(child, "NodeConns");

    CHECK(find_on_tree(r, tree, names().make("MorphNodeWeight")) == nullptr);
    CHECK_EQ(int(array_length(tree, "RootMorphNodes")), roots_before);
    CHECK_EQ(int(array_length(root, "NodeConns")), conns_before);
    CHECK_EQ(int(array_length(child, "NodeConns")), child_conns_before);
    CHECK_NEAR(float_prop(child, "NodeWeight"), 0.25f, 1e-6f);
    // Reading the collection did not reorder or duplicate the roots.
    CHECK(find_on_tree(r, tree, names().make("OtherWeight")) == root);
    CHECK(find_on_tree(r, tree, names().make("ChildWeight")) == child);
}

// A weight node's connector children are part of the collection; a null child
// entry is skipped.
TEST(morph_node_null_child_skipped) {
    if (skip_if_no_data() || !rig().ok) return;
    Rig& r = rig();
    const Name wanted = names().make("MorphNodeWeight");
    Object* tree = new_tree();
    Object* root = new_weight_node(names().make("OtherWeight"));
    Object* child = new_weight_node(wanted);
    CHECK(tree && root && child);
    CHECK(add_children(root, {nullptr, child}));
    CHECK(push_object(tree, "RootMorphNodes", root));
    CHECK(find_on_tree(r, tree, wanted) == child);

    // A null root in RootMorphNodes is skipped.
    Object* tree2 = new_tree();
    CHECK(tree2 != nullptr);
    CHECK(push_object(tree2, "RootMorphNodes", nullptr));
    CHECK(push_object(tree2, "RootMorphNodes", root));
    CHECK(find_on_tree(r, tree2, wanted) == child);
}

// MorphNodeWeight.SetNodeWeight writes NodeWeight from its argument; the weight
// it scales the node's children with is stored, and the one limitation note says
// the morph targets themselves are not applied.
TEST(morph_node_weight_set_node_weight) {
    if (skip_if_no_data() || !rig().ok) return;
    Rig& r = rig();
    const Name wanted = names().make("MorphNodeWeight");
    Object* tree = new_tree();
    Object* node = new_weight_node(wanted);
    CHECK(tree && node);
    CHECK(push_object(tree, "RootMorphNodes", node));
    set_float_prop(node, "NodeWeight", 0.0f);
    set_float_prop(node, "OldNodeWeight", 0.5f);

    // The retail body writes the new weight and nothing else.
    CHECK(set_node_weight(r, node, 0.75f));
    CHECK_NEAR(float_prop(node, "NodeWeight"), 0.75f, 1e-6f);
    CHECK_NEAR(float_prop(node, "OldNodeWeight"), 0.5f, 1e-6f);

    // A second call replaces it: DoMorph passes a clamped 0..1 value each tick.
    CHECK(set_node_weight(r, node, 1.0f));
    CHECK_NEAR(float_prop(node, "NodeWeight"), 1.0f, 1e-6f);
    CHECK(set_node_weight(r, node, 0.0f));
    CHECK_NEAR(float_prop(node, "NodeWeight"), 0.0f, 1e-6f);

    // The sequence the W1 caller runs: find the node through the component's
    // tree, then write the weight the lookup handed back.
    Object* component = new_component(tree);
    Object* found = find_on_component(r, component, wanted);
    CHECK(found == node);
    CHECK(set_node_weight(r, found, 0.4f));
    CHECK_NEAR(float_prop(node, "NodeWeight"), 0.4f, 1e-6f);

    // Stored, not rendered: the limitation is recorded once for the world.
    bool noted = false;
    for (const std::string& note : r.world->notes())
        if (note.find("SetNodeWeight") != std::string::npos &&
            note.find("morph targets") != std::string::npos)
            noted = true;
    CHECK(noted);
}
