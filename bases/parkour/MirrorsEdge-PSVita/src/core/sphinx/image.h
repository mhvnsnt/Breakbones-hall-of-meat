#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

namespace amr::sphinx {

using Id = uint32_t;
constexpr Id invalid_id = std::numeric_limits<Id>::max();

struct Range {
    Id first = 0;
    uint32_t count = 0;
};

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

enum class Opcode : uint8_t {
    PlayAnim = 0,
    WaitTime = 2,
    PreAttackDist = 4,
    DestroyComponent = 6,
    ChangeMaterial = 7,
    ConditionJump = 14,
    ChangeFightConditionIndex = 15,
    Exit = 17,
    RandomJump = 23,
    AttachAlice = 25,
    RunAnotherPackage = 26,
    ToggleSubcondition = 43,
    ToggleLoopSound = 44,
    ToggleLoopParticle = 45,
    ToggleDesiredBlockingCheck = 46,
    ToggleNpcGodMode = 50
};

enum class Selector : uint8_t {
    LastSequenceHitPlayer = 0,
    NoBlockToPlayer = 1,
    DistPlayer = 2,
    AnglePlayer = 4,
    SelfHpAbsolute = 6,
    SelfInPlayerCamaraView = 7,
    CheckComponentAttach = 9,
    CheckCurrentConditionIndex = 10,
    NumberOfTeammatesAttacking = 11,
    TriggerCountZero = 12,
    DistPlayerZ = 16,
    CheckNPCAttachedActorAlive = 24,
    CheckAliceAtNPCLeftOrRight = 26,
    CheckGDGlobeValue = 28
};

enum class Comparison : uint8_t { Equal = 0, Greater = 1, Less = 2 };

struct Condition {
    Selector selector = Selector::LastSequenceHitPlayer;
    Comparison comparison = Comparison::Equal;
    int32_t extra = 0;
    int32_t value = 0;
};

struct Animation {
    Id name = 0;  // image text offset
    int32_t index = 0;
    int32_t pitch = 0, yaw = 0, roll = 0;
    int32_t lock_index = -1;
    bool switch_lock_target = false;
    bool clear_hit = false;
    bool break_on_package_switch = false;
};

struct AttachAlice {
    Animation attach, detach;
    float time = 0;
};

struct Approach {
    float distance_m = 0;
    float speed_m_per_s = 0;
    float refresh_seconds = 0;
    float tolerance_m = 0;
    bool face_player = false;
    bool stop_on_npc = false;
    bool camera_direction = false;
};

struct AssetKey {
    Id package = 0;  // image text offset
    uint32_t export_number = 0;  // one-based
    Id fallback_path = 0;  // for synthesized objects without an export
};

enum class ValueKind : uint8_t {
    Byte, Int, Bool, Float, Name, String, Object, Class, Component, Struct, Array, Delegate, Interface
};

// Float and Int store 32-bit value bits. Name/String store text offsets, Object/Class/Component
// store asset-table indices, Struct refers to fields and Array to values.
struct Value {
    Id data = 0;
    uint16_t count = 0;
    ValueKind kind = ValueKind::Int;
    uint8_t reserved = 0;
};

struct Field {
    Id name = 0;
    Value value;
};

struct Record {
    Id asset = invalid_id;
    Id type = 0;  // image text offset
    Id owner = invalid_id;  // asset-table index of the reflected outer
    Range fields;
};

struct Action {
    Id record = invalid_id;
    // Branch target for ConditionJump, cooked package-list index for
    // RunAnotherPackage, variant index for ChangeFightConditionIndex.
    int32_t argument = 0;
    // Side-table range for ConditionJump/RandomJump. Otherwise first identifies
    // the typed operand or the requested package name and count is zero.
    Range operand;
    Opcode opcode = Opcode::Exit;
    uint8_t flags = 0;
};

enum TransferFlag : uint8_t { SaveContext = 1, UseCookedIndex = 2 };
enum VariantFlag : uint8_t { RestorePrevious = 1, CleanOld = 2, BreakPackage = 4 };

struct PackageDef {
    Id record = invalid_id;
    Id name = 0;
    Range slots;
};

struct PawnDef {
    Id record = invalid_id;
    Id family = 0;  // pawn class name
    Range packages;
    Range health_packages;
};

// An owning level image. The published API exposes only read access. Records,
// strings and table indices have no dependency on linker or loader lifetime.
class Image {
public:
    struct Tables {
        std::vector<char> text{0};
        std::vector<AssetKey> assets;
        std::vector<Field> fields;
        std::vector<Value> values;
        std::vector<Record> records;
        std::vector<Action> actions;
        std::vector<Condition> conditions;
        std::vector<int32_t> targets;
        std::vector<Animation> animations;
        std::vector<AttachAlice> attachments;
        std::vector<Approach> approaches;
        std::vector<float> waits;
        std::vector<Id> slots;
        std::vector<PackageDef> packages;
        std::vector<Id> package_lists;
        std::vector<PawnDef> pawns;
    };

    explicit Image(Tables tables);
    const Tables& data() const { return tables_; }
    std::string_view text(Id id) const;
    Id find_pawn(std::string_view package, uint32_t export_number) const;
    Id find_package(std::string_view package, uint32_t export_number) const;
    Id find_record(Id asset) const;
    bool same_name(Id a, Id b) const;
    const Field* find_field(Range fields, std::string_view name) const;
    size_t bytes() const;

private:
    bool matches(Id record, std::string_view package, uint32_t export_number) const;
    Tables tables_;
};

}  // namespace amr::sphinx
