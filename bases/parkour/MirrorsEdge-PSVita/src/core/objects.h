// Runtime object model. This is the runtime's own layout, not UE3's C++
// classes: script semantics only need names, outers, classes, the field graph
// and property storage. Natives are reimplemented against this model.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "names.h"
#include "object_set.h"
#include "object_set.h"

namespace amr {

class Package;
struct Class;
struct Property;
enum class HeaderProperty : uint8_t { Unlinked, None, Class, Name, Outer };
struct StateFrame;
struct Object;
struct Frame;
class Vm;
using NativeFn = void (*)(Vm&, Frame&, Object*, uint8_t*);

enum class ObjKind : uint8_t {
    Object,
    Package,
    Class,
    ScriptStruct,
    State,
    Function,
    Enum,
    Const,
    Property,
};

enum class PropKind : uint8_t {
    None,
    Byte,
    Int,
    Bool,
    Float,
    Object,
    Class,
    Component,
    Name,
    Str,
    Struct,
    Array,
    Map,
    Delegate,
    Interface,
};

const char* prop_kind_name(PropKind k);

// Bits of Object::lifetime. The low bits are the object's PathIndex entry
// plus one, so its path leaves without a search over the surviving paths.
constexpr uint32_t kPathEntry = 0x03ffffff;
constexpr uint32_t kManyPaths = 0x04000000;  // indexed under several paths: search for them
constexpr uint32_t kMayLeave = 0x08000000;   // can go with a streamed level, see departures.h
constexpr uint32_t kHolder = 0x10000000;     // on the linker's list of holders
constexpr uint32_t kLeft = 0x20000000;       // gone; only its memory is still there
constexpr uint32_t kMayDie = 0x40000000;     // an actor made by script, or a part of one
constexpr uint32_t kAsleep = 0x80000000;     // the actor loop passes it by, see World::wake

struct Object {
    ObjKind kind = ObjKind::Object;
    bool parsed = false;
    bool synthesized = false;  // native-only object the packages import but never export
    bool skip_desired_npc_blocking = false;  // Native bypass bit, unavailable to script.
    Name name;
    // Every property read goes through outer, cls or props, and a collision
    // filter through package. Together they fill the end of one 32-byte cache
    // line on the Vita, where a miss costs more than the read itself.
    Object* outer = nullptr;
    Class* cls = nullptr;          // class of this object (UClass of an instance)
    uint8_t* props = nullptr;      // property storage for instances, CDOs and archetypes
    Package* package = nullptr;    // package the export lives in (null if synthesized)
    uint32_t id = 0;               // index in the linker's object table
    int32_t props_size = 0;        // allocated byte size of props (may exceed cls->props_size)
    uint64_t flags = 0;            // EObjectFlags
    Object* archetype = nullptr;
    int32_t export_index = -1;     // index into package->exports(), -1 if synthesized
    StateFrame* state = nullptr;   // script state, created on demand
    uint32_t lifetime = 0;         // the linker's bookkeeping, see kPathEntry

    bool is_field() const { return kind != ObjKind::Object && kind != ObjKind::Package; }
    std::string path() const;  // "Package.Outer.Name"
    bool is_a(const Class* c) const;
    Object() = default;
    Object(const Object& other);
    Object& operator=(const Object&) = delete;
    virtual ~Object();
};

#if defined(__vita__)
static_assert(sizeof(Object) == 64, "Vita Object must stay 64 bytes");
#endif

struct Field : Object {
    Field* next = nullptr;
};

// One slot of Struct::prop_index: a property name key and its property.
// Empty slots have prop == nullptr; the key is name_key() of the property.
struct PropSlot {
    uint64_t key = 0;
    Property* prop = nullptr;
};

struct DecodedScript;

// The decoded copy of a script (vm_decoded.h). Copying a Struct leaves it out.
struct DecodedSlot {
    DecodedSlot() = default;
    DecodedSlot(const DecodedSlot&) {}
    DecodedSlot& operator=(const DecodedSlot&) = delete;
    ~DecodedSlot() { reset(); }
    void reset();
    // The next run makes another copy. A frame that runs this one goes on.
    void outdate();
    DecodedScript* script = nullptr;
    uint8_t runs = 0;  // before the copy is worth making
};

struct CopyPlan;

// How to copy a value of a struct or class (props.cpp), made on its first
// copy. Copying a Struct leaves it out.
struct CopySlot {
    CopySlot() = default;
    CopySlot(const CopySlot&) {}
    CopySlot& operator=(const CopySlot&) = delete;
    ~CopySlot();
    std::atomic<const CopyPlan*> plan{nullptr};
};

struct Struct : Field {
    Struct* super = nullptr;           // SuperField (stored in UField before v756)
    Field* children = nullptr;
    int32_t script_size_mem = 0;       // ScriptBytecodeSize (in-memory layout)
    int32_t script_size_disk = 0;      // ScriptStorageSize (on-disk layout)
    std::vector<uint8_t> script;       // bytecode in the runtime's memory layout
    DecodedSlot decoded;
    mutable CopySlot copy;
    // Layout, computed by Linker::link_struct.
    int32_t props_size = 0;
    int32_t min_align = 1;
    bool linked = false;
    std::vector<Property*> own_props;  // this struct's own properties, declaration order
    std::vector<Property*> all_props;  // super chain first, then own
    // Open-addressed table over all_props. The most derived declaration wins.
    // Built at link time above 16 fields when this type adds declarations.
    // Types without declarations use their parent's lookup. Small types
    // keep the linear scan.
    std::vector<PropSlot> prop_index;
    Property* find_prop(Name n) const;
};

struct ScriptStruct : Struct {
    bool trivial_copy = false;     // members cover every byte without bitfields
    bool trivial_destroy = false;  // no nested allocation to release
    uint32_t struct_flags = 0;
    int32_t defaults_offset = -1;      // tagged defaults inside the export body
    std::vector<uint8_t> defaults;     // instantiated default value (props_size bytes)
};

struct Function : Struct {
    uint16_t inative = 0;
    uint8_t oper_precedence = 0;
    uint32_t func_flags = 0;
    uint16_t rep_offset = 0;
    // Derived at link time.
    int32_t num_parms = 0;
    int32_t parms_size = 0;
    Property* return_prop = nullptr;
    Name friendly;  // = name; operators keep their symbol in the name
    uint8_t fast_body = 0;         // Verified cooked script body, if recognized.
    bool has_out_parms = true;        // conservative for unlinked fixtures
    bool has_owning_locals = true;
    const Vm* native_owner = nullptr;
    NativeFn native_fn = nullptr;
};

struct State : Struct {
    uint64_t probe_mask = 0;
    uint64_t ignore_mask = 0;          // present before v691
    uint16_t label_table_offset = 0;
    uint32_t state_flags = 0;
    std::vector<std::pair<Name, Object*>> func_map;
    std::unordered_map<uint64_t, Function*> funcs;  // own functions by name key
};

struct Class : State {
    uint32_t class_flags = 0;
    Object* within = nullptr;
    Name config_name;
    Name dll_bind_name;
    Object* cdo = nullptr;  // ClassDefaultObject
    std::vector<std::pair<Name, Object*>> component_defaults;
    std::vector<std::pair<Object*, Object*>> interfaces;
    bool intrinsic = false;  // synthesized: Core's native-only classes (Class, Function, ...)
    mutable uint8_t mover = 0;  // cache of note_mover_store(): 0 unknown, 1 no, 2 yes
    Class* super_class() const { return static_cast<Class*>(super); }
};

struct Enum : Field {
    std::vector<Name> values;
};

struct Const : Field {
    std::string value;
};

struct Property : Field {
    PropKind pk = PropKind::None;
    int32_t array_dim = 1;
    uint64_t prop_flags = 0;
    uint16_t rep_offset = 0;
    Object* ref = nullptr;   // Enum (byte), PropertyClass, Struct, Inner, Function (delegate), Key (map)
    Object* ref2 = nullptr;  // MetaClass, SourceDelegate, Value (map)
    // Layout.
    int32_t offset = 0;
    int32_t elem_size = 0;
    uint32_t bool_mask = 0;
    HeaderProperty header = HeaderProperty::Unlinked;
    mutable uint8_t refers = 0;  // cache of holds_references(): 0 unknown, 1 no, 2 yes
    bool watched = false;  // the tick keeps an answer that hangs on this field: see World::stored
    bool poses = false;    // a watched field that places an actor or a component
    bool aims = false;     // a watched field that can make a projectile target of an actor
    int32_t size() const { return elem_size * array_dim; }
};

inline uint64_t name_key(Name n) { return (uint64_t(uint32_t(n.number)) << 32) | n.index; }

// Function flags (EFunctionFlags).
constexpr uint32_t FUNC_Final = 0x00000001;
constexpr uint32_t FUNC_Defined = 0x00000002;
constexpr uint32_t FUNC_Iterator = 0x00000004;
constexpr uint32_t FUNC_Latent = 0x00000008;
constexpr uint32_t FUNC_PreOperator = 0x00000010;
constexpr uint32_t FUNC_Singular = 0x00000020;
constexpr uint32_t FUNC_Net = 0x00000040;
constexpr uint32_t FUNC_Simulated = 0x00000100;
constexpr uint32_t FUNC_Exec = 0x00000200;
constexpr uint32_t FUNC_Native = 0x00000400;
constexpr uint32_t FUNC_Event = 0x00000800;
constexpr uint32_t FUNC_Operator = 0x00001000;
constexpr uint32_t FUNC_Static = 0x00002000;
constexpr uint32_t FUNC_HasOptionalParms = 0x00004000;
constexpr uint32_t FUNC_Const = 0x00008000;
constexpr uint32_t FUNC_Delegate = 0x00100000;
constexpr uint32_t FUNC_HasOutParms = 0x00400000;
constexpr uint32_t FUNC_HasDefaults = 0x00800000;
// Our own bit: this native moves nothing and switches no collision. See world_touches in vm_inline.h.
constexpr uint32_t FUNC_Still = 0x80000000;

// Property flags (EPropertyFlags), low bits used by the VM.
constexpr uint64_t CPF_Edit = 0x0000000000000001ull;
constexpr uint64_t CPF_Const = 0x0000000000000002ull;
constexpr uint64_t CPF_OptionalParm = 0x0000000000000010ull;
constexpr uint64_t CPF_Net = 0x0000000000000020ull;
constexpr uint64_t CPF_Parm = 0x0000000000000080ull;
constexpr uint64_t CPF_OutParm = 0x0000000000000100ull;
constexpr uint64_t CPF_SkipParm = 0x0000000000000200ull;
constexpr uint64_t CPF_ReturnParm = 0x0000000000000400ull;
constexpr uint64_t CPF_CoerceParm = 0x0000000000000800ull;
constexpr uint64_t CPF_Native = 0x0000000000001000ull;
constexpr uint64_t CPF_Transient = 0x0000000000002000ull;
constexpr uint64_t CPF_Config = 0x0000000000004000ull;
constexpr uint64_t CPF_Localized = 0x0000000000008000ull;
constexpr uint64_t CPF_Component = 0x0000000000080000ull;
constexpr uint64_t CPF_DuplicateTransient = 0x0000000000200000ull;
constexpr uint64_t CPF_NeedCtorLink = 0x0000000000400000ull;

// State flags.
constexpr uint32_t STATE_Editable = 0x00000001;
constexpr uint32_t STATE_Auto = 0x00000002;
constexpr uint32_t STATE_Simulated = 0x00000004;

}  // namespace amr
