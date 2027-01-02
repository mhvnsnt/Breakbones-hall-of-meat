#include "vm.h"
#include "exit_step.h"
#include "vm_inline.h"
#include "script_profile.h"

#include "perf.h"
#include "ue_math.h"
#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace amr {

using namespace vm_detail;

namespace {

#ifdef AMR_FIGHT_DIAGNOSTICS
void trace_lock_dispatch(World* world, Object* receiver, Function* fn) {
    static const bool enabled = std::getenv("AMR_LOCK_TRACE") != nullptr;
    if (!enabled || !world || !receiver) return;
    const auto name = names().str(fn->name);
    if (name != "ChangeCameraMode" && name != "PostLockOff" &&
        name != "ClearTargetInfo" && name != "LockOnModeDeactivated" &&
        name != "ChangeTargetFromDeadActor" && name != "OnNPCDied" &&
        name != "OnNotLockedOn" && name != "SetAPCTargetingInfo") return;
    auto* controller = name == "PostLockOff" || name == "SetAPCTargetingInfo"
                           ? world->get_object(receiver, "APC") : receiver;
    auto* target = world->get_object(controller, "TargetingActor");
    auto* pawn = world->get_object(controller, "MyAlicePawn");
    std::fprintf(stderr,
        "LOCK f%d %s receiver=%s target=%s live=%d retain=%d targeting=%d can_lock=%d locked=%d\n",
        world->frame(), fn->path().c_str(), receiver->path().c_str(),
        target ? target->path().c_str() : "None", world->is_live(target),
        world->get_bool(pawn, "bEnableTargetOnDestroyedActor"),
        world->get_bool(controller, "bTargetingModeActive"),
        world->get_bool(name == "OnNotLockedOn" ? receiver : target, "bCanBeLockedOn"),
        world->get_bool(name == "OnNotLockedOn" ? receiver : target, "bLockedOn"));
}

void trace_breakable_dispatch(World* world, Object* receiver, Function* fn) {
    static const bool enabled = std::getenv("AMR_BREAKABLE_TRACE") != nullptr;
    if (!enabled || !world || !receiver) return;
    auto* shell = world->linker().find_class("AliceGame.GameBreakableActor");
    const auto name = names().str(fn->name);
    if (!(shell && receiver->is_a(shell)) && name != "OnBreakableActorDestroyed" &&
        name != "Bump" && name != "FireImpulse") return;
    if (name != "Bump" && name != "TakeDamage" && name != "TakeLastDamage" &&
        name != "BreakLastApart" && name != "SetCollision" && name != "SetPhysics" &&
        name != "HideBActor" && name != "DropPickups" && name != "SetTimer" &&
        name != "OnBreakableActorDestroyed" && name != "TriggerEventClass" &&
        name != "PawnSubObjects" && name != "FireImpulse") return;
    std::printf("breakable tick %d %s %s\n", world->frame(), fn->path().c_str(), receiver->path().c_str());
}

#endif

CoreOp inline_core_op(const std::string& path, CoreOp op) {
    if (op != CoreOp::None) return op;
    constexpr char prefix[] = "Core.Object.";
    if (path.compare(0, sizeof(prefix) - 1, prefix) != 0) return CoreOp::None;
    const std::string_view name(path.c_str() + sizeof(prefix) - 1);
    if (name == "Multiply_FloatFloat") return static_cast<CoreOp>(InlineMultiplyFloat);
    if (name == "Add_FloatFloat") return static_cast<CoreOp>(InlineAddFloat);
    if (name == "Subtract_FloatFloat") return static_cast<CoreOp>(InlineSubtractFloat);
    if (name == "EqualEqual_FloatFloat") return static_cast<CoreOp>(InlineEqualFloat);
    if (name == "NotEqual_FloatFloat") return static_cast<CoreOp>(InlineNotEqualFloat);
    if (name == "EqualEqual_IntInt") return static_cast<CoreOp>(InlineEqualInt);
    if (name == "NotEqual_IntInt") return static_cast<CoreOp>(InlineNotEqualInt);
    if (name == "Greater_IntInt") return static_cast<CoreOp>(InlineGreaterInt);
    if (name == "Less_IntInt") return static_cast<CoreOp>(InlineLessInt);
    if (name == "LessEqual_IntInt") return static_cast<CoreOp>(InlineLessEqualInt);
    if (name == "GreaterEqual_IntInt") return static_cast<CoreOp>(InlineGreaterEqualInt);
    if (name == "MultiplyEqual_FloatFloat") return static_cast<CoreOp>(InlineMultiplyEqualFloat);
    if (name == "AddEqual_FloatFloat") return static_cast<CoreOp>(InlineAddEqualFloat);
    if (name == "SubtractEqual_FloatFloat") return static_cast<CoreOp>(InlineSubtractEqualFloat);
    if (name == "Add_VectorVector") return static_cast<CoreOp>(InlineAddVector);
    if (name == "Subtract_VectorVector") return static_cast<CoreOp>(InlineSubtractVector);
    if (name == "Multiply_VectorFloat") return static_cast<CoreOp>(InlineMultiplyVectorFloat);
    if (name == "Multiply_FloatVector") return static_cast<CoreOp>(InlineMultiplyFloatVector);
    if (name == "Multiply_VectorVector") return static_cast<CoreOp>(InlineMultiplyVector);
    if (name == "EqualEqual_BoolBool") return static_cast<CoreOp>(InlineEqualBool);
    if (name == "NotEqual_BoolBool") return static_cast<CoreOp>(InlineNotEqualBool);
    if (name == "Subtract_PreFloat") return static_cast<CoreOp>(InlineSubtractPreFloat);
    if (name == "Abs") return static_cast<CoreOp>(InlineAbs);
    if (name == "Square") return static_cast<CoreOp>(InlineSquare);
    return CoreOp::None;
}

std::string fmt_float(float f, int digits = 4) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", digits, double(f));
    return b;
}

}  // namespace

Vm::Vm(Linker& lk)
    : lk_(lk), output_links_name_(names().make("OutputLinks")), by_index_(4096, nullptr),
      inline_core_by_index_(by_index_.size(), CoreOp::None) {
    stack_.resize(kStackBytes);
    // Defer recognition until the startup native registrations have settled.
    me_fast_paths_pending_ = lk.profile() == GameProfile::MirrorsEdge;
    forget_decoded();  // the linker may have scripts decoded for another Vm
    if (me_fast_paths_pending_ && !vm_original_code) code_mode_ = VmCode::Decoded;
#ifndef ME_VITA
    open_trace();
#endif
}

Vm::~Vm() {
    begin_exit_step("script objects");
#ifndef ME_VITA
    close_trace();
#endif
    free_retired();
    while (!states_.empty()) forget_state(states_.begin()->first);
    for (const auto& entry : by_func_) {
        auto* fn = entry.first;
        if (fn->native_owner == this) {
            fn->native_owner = nullptr;
            fn->native_fn = nullptr;
        }
    }
    for (const auto& o : created_) {
        if (!o->props) continue;
        struct_destroy(o->cls, o->props);
        std::free(o->props);
        o->props = nullptr;
        o->props_size = 0;
    }
    if (!lk_.tracks_departures()) return;
    for (const auto& o : created_) o->lifetime |= kLeft;
    lk_.forget_holders();
    lk_.unindexed_ = true;  // linker objects may still point at the objects freed here
}

// A cloned class has a new identity and no running script state.
Object::Object(const Object& other)
    : kind(other.kind), parsed(other.parsed), synthesized(other.synthesized),
      skip_desired_npc_blocking(other.skip_desired_npc_blocking), name(other.name),
      outer(other.outer), cls(other.cls), package(other.package), export_index(other.export_index),
      id(other.id), props_size(other.props_size), flags(other.flags), archetype(other.archetype),
      props(other.props) {}

Object::~Object() {
    while (state) state->owner->forget_state(this);
}

void Vm::fail(const Frame* f, const std::string& msg) {
    std::string where;
    if (f && f->node) {
        char b[32];
        std::snprintf(b, sizeof b, " @%d", f->ip);
        where = " in " + f->node->path() + b;
    }
    throw VmError{msg + where};
}

void Vm::fail(const Frame* f, const char* msg) {
    fail(f, std::string(msg));
}

void Vm::warn(const Frame& f, const std::string& msg) {
    if (log_.size() < 10000) log_.push_back((f.node ? f.node->path() + ": " : std::string()) + msg);
}

bool Vm::register_native(const std::string& path, NativeFn fn) {
    return bind_native(path, fn, CoreOp::None, false);
}

uint64_t world_touches = 0;

// What the script of a guard calls between two questions about the same goal. Each of these natives was read: it answers, or
// it writes fields of the guard, of his controller or of his manager that no sweep reads. PushState runs script, which counts
// for itself. Do not add a native here that moves an actor, spawns or destroys one, or switches its collision.
static bool still_native(const std::string& path) {
    static const std::unordered_set<std::string> still{
        "Core.Object.PushState", "Core.Object.VSizeSq", "Engine.Controller.ActorReachable", "Engine.Controller.InLatentExecution",
        "Engine.Pawn.ReachedDestination", "TdGame.TdAIController.ClosestFriend", "TdGame.TdAIController.SetMoveTarget",
        "TdGame.TdAIManager.GetNumberOfFriendsWithinRadius2D", "TdGame.TdAIManager.SetLastSeenLocation",
        "TdGame.TdBotPawn.GetCurrentPose", "TdGame.TdBotPawn.IsBusyCrouching", "TdGame.TdPathLimits.Contains",
        "TdGame.TdPawn.IsInMove"};
    return still.count(path) != 0;
}

bool Vm::bind_native(const std::string& path, NativeFn fn, CoreOp op, bool core_registration) {
    Object* o = lk_.find(path, "Function");
    if (!o || o->kind != ObjKind::Function) return false;
    auto* f = static_cast<Function*>(o);
    if (pc_script(f) && !(f->func_flags & FUNC_Native)) return false;
    if (native_fn_by_index_.size() < by_index_.size())
        native_fn_by_index_.resize(by_index_.size(), nullptr);
    // ME predicates use only indexed operators. Keep them enabled when
    // startup or streaming installs unrelated, unindexed game natives.
    if (f->inative || lk_.profile() != GameProfile::MirrorsEdge) fast_path_mode_ = VmFastPath::Off;
    if (f == core_acos_) core_acos_ = nullptr;
    if (f->inative < core_native_indices_.size()) core_native_indices_.reset(f->inative);
    by_func_[f] = fn;
    f->native_owner = this;
    f->native_fn = fn;
    f->func_flags = still_native(path) ? f->func_flags | FUNC_Still : f->func_flags & ~FUNC_Still;
    if (f->inative && f->inative < by_index_.size()) {
        forget_decoded();  // an operator may no longer be the one of Core
        by_index_[f->inative] = fn;
        inline_core_by_index_[f->inative] = core_registration ? inline_core_op(path, op) : op;
        native_fn_by_index_[f->inative] = f;
    }
    return true;
}

NativeFn Vm::native_of(const Function* fn) const {
    if (!fn) return nullptr;
    if (fn->native_owner == this) return fn->native_fn;
    if (auto it = by_func_.find(const_cast<Function*>(fn)); it != by_func_.end()) return it->second;
    // A class that declares a native of its parent again has its own exec in the tables of the PC (0x010fce50 looks
    // up the class and the name), and that exec calls the same virtual method. One body serves both here.
    if (!(fn->func_flags & FUNC_Native) || !fn->outer || fn->outer->kind != ObjKind::Class) return nullptr;
    for (auto* cls = static_cast<const Class*>(fn->outer)->super_class(); cls; cls = cls->super_class())
        if (const auto own = cls->funcs.find(name_key(fn->name)); own != cls->funcs.end())
            return own->second->func_flags & FUNC_Native ? native_of(own->second) : nullptr;
    return nullptr;
}

// The one place a native implementation runs, so the per-native profile sees
// every path (bytecode call, host event, timer) and costs a branch when off.
void Vm::run_native(const Function* fn, NativeFn nf, Frame& f, Object* self, uint8_t* result) {
    if (!perf::exclusive_on && !perf::on) {
        nf(*this, f, self, result);
        return;
    }
    perf::Category family = perf::kNativeCalls;
    if (perf::exclusive_on) {
        static uint64_t generation = 0;
        static std::unordered_map<const Function*, perf::Category> families;
        if (generation != linker_generation()) { families.clear(); generation = linker_generation(); }
        auto it = families.find(fn);
        if (it == families.end()) {
            const std::string path = fn->path();
            if (path.find("Anim") != std::string::npos || path.find("Skel") != std::string::npos)
                family = perf::kNativeAnim;
            else if (path.find("Audio") != std::string::npos || path.find("Sound") != std::string::npos || path.find("Music") != std::string::npos)
                family = perf::kNativeAudio;
            else if (path.find("Seq") != std::string::npos) family = perf::kNativeKismet;
            else if (path.find("Cam") != std::string::npos) family = perf::kNativeCamera;
            else if (path.rfind("Core.", 0) == 0) family = perf::kNativeCore;
            else if (path.rfind("Engine.", 0) == 0) family = perf::kNativeEngine;
            else family = perf::kNativeGame;
            it = families.emplace(fn, family).first;
        }
        family = it->second;
    }
#ifndef __vita__
    auto* native_detail = perf::exclusive_on && script_profile::active ? script_profile::native_row(fn, f) : nullptr;
    script_profile::Invocation profile_native(fn, self, nullptr, script_profile::Invocation::Kind::Native);
    perf::ExclusiveZone native_zone(family, native_detail);
#else
    perf::ExclusiveZone native_zone(family);
#endif
    if (!perf::on) {
        nf(*this, f, self, result);
        return;
    }
    perf::native_stack.push_back(perf::NativeFrame{perf::now_us(), 0});
    nf(*this, f, self, result);
    const perf::NativeFrame top = perf::native_stack.back();
    perf::native_stack.pop_back();
    const uint64_t total = perf::now_us() - top.t0;
    perf::note_native(fn, [&] { return fn->path(); }, total - top.child_us);
    if (!perf::native_stack.empty()) perf::native_stack.back().child_us += total;
}

uint8_t* Vm::alloc_locals(int32_t size) {
    size_t aligned = (size_t(std::max(size, 0)) + 15) & ~size_t(15);
    if (stack_top_ + aligned > stack_.size()) fail(nullptr, "script stack overflow");
    uint8_t* p = stack_.data() + stack_top_;
    stack_top_ += aligned;
    std::memset(p, 0, aligned);
    return p;
}

void Vm::free_locals(uint8_t* p, int32_t) { stack_top_ = size_t(p - stack_.data()); }

// --- operand readers -------------------------------------------------------
uint16_t Vm::read_u16(Frame& f) {
    if (f.ip + 2 > f.code_size) fail(&f, "code overrun");
    uint16_t v = mem_u16(f.code + f.ip);
    f.ip += 2;
    return v;
}

inline Object* Vm::obj_at(Frame& f) {
    const int width = f.operand_width ? f.operand_width : script_ptr_size(f.node);
    if (f.ip + width > f.code_size) fail(&f, "code overrun");
    const uint8_t* operand = f.code + f.ip;
    f.ip += width;
    return lk_.object(mem_u32(operand));
}

inline Name Vm::name_at(Frame& f) {
    if (f.ip + 8 > f.code_size) fail(&f, "code overrun");
    Name n = mem_name(f.code + f.ip);
    f.ip += 8;
    return n;
}

inline Property* Vm::prop_at(Frame& f) {
    Object* o = obj_at(f);
    if (!o || o->kind != ObjKind::Property) fail(&f, "operand is not a property");
    auto* p = static_cast<Property*>(o);
    if (o->synthesized) synthesized_operand(f, o);
    return p;
}

// --- native parameter readers (P_GET_*) -----------------------------------
// When a native runs from a parameter buffer (called from host code or an
// event), each read takes the next CPF_Parm property's value instead.
static Property* next_buffer_parm(Vm& vm, Frame& f) {
    auto* fn = static_cast<Function*>(f.node);
    while (f.next_parm < fn->own_props.size()) {
        Property* p = fn->own_props[f.next_parm++];
        if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm)) return p;
    }
    vm.fail(&f, "native read past its parameters");
}

// Consume common literal arguments without recursing through step. Literals
// leave the last lvalue intact. A cast of a byte literal counts as two steps.
int32_t Vm::get_int(Frame& f) {
    int32_t v = 0;
    if (f.parm_buffer) { std::memcpy(&v, f.locals + next_buffer_parm(*this, f)->offset, 4); return v; }
    skipped_optional_ = false;
    if (f.ip < f.code_size) {
        const auto token = f.code[f.ip];
        if (token == EX_IntZero || token == EX_IntOne) {
            ++stats_.steps;
            ++f.ip;
            return token == EX_IntOne;
        }
        if (token == EX_IntConst && f.code_size - f.ip >= 5) {
            ++stats_.steps;
            f.ip += 5;
            return mem_i32(f.code + f.ip - 4);
        }
        if (token == EX_PrimitiveCast && f.code_size - f.ip >= 4 &&
            f.code[f.ip + 1] == 0x3A && f.code[f.ip + 2] == EX_ByteConst) {
            stats_.steps += 2;
            f.ip += 4;
            return f.code[f.ip - 1];
        }
    }
    step(f, f.object, reinterpret_cast<uint8_t*>(&v));
    return v;
}
float Vm::get_float(Frame& f) {
    float v = 0;
    if (f.parm_buffer) { std::memcpy(&v, f.locals + next_buffer_parm(*this, f)->offset, 4); return v; }
    skipped_optional_ = false;
    if (f.code_size - f.ip >= 5 && f.code[f.ip] == EX_FloatConst) {
        ++stats_.steps;
        f.ip += 5;
        return mem_f32(f.code + f.ip - 4);
    }
    step(f, f.object, reinterpret_cast<uint8_t*>(&v));
    return v;
}
bool Vm::get_bool(Frame& f) {
    uint32_t v = 0;
    if (f.parm_buffer) { std::memcpy(&v, f.locals + next_buffer_parm(*this, f)->offset, 4); return v != 0; }
    skipped_optional_ = false;
    if (f.ip < f.code_size && f.code[f.ip] == EX_BoolVariable) {
        ++f.ip;
        ++stats_.steps;
        prop_addr = nullptr;
        step(f, f.object, nullptr);
        return prop_addr && prop && bool_get(prop, prop_addr);
    }
    if (f.ip < f.code_size && f.code[f.ip] >= EX_ExtendedNative) {
        ++f.ip;
        ++stats_.steps;
        step_native(f, f.object, reinterpret_cast<uint8_t*>(&v));
    } else {
        step(f, f.object, reinterpret_cast<uint8_t*>(&v));
    }
    return v != 0;
}
uint8_t Vm::get_byte(Frame& f) {
    uint8_t v = 0;
    if (f.parm_buffer) return *(f.locals + next_buffer_parm(*this, f)->offset);
    skipped_optional_ = false;
    step(f, f.object, &v);
    return v;
}
Name Vm::get_name(Frame& f) {
    Name v;
    if (f.parm_buffer) { std::memcpy(&v, f.locals + next_buffer_parm(*this, f)->offset, 8); return v; }
    skipped_optional_ = false;
    step(f, f.object, reinterpret_cast<uint8_t*>(&v));
    return v;
}
Object* Vm::get_object(Frame& f) {
    Object* v = nullptr;
    if (f.parm_buffer) { std::memcpy(&v, f.locals + next_buffer_parm(*this, f)->offset, sizeof v); return v; }
    skipped_optional_ = false;
    if (f.ip < f.code_size && f.code[f.ip] == EX_NoObject) {
        ++stats_.steps;
        ++f.ip;
        return nullptr;
    }
    step(f, f.object, reinterpret_cast<uint8_t*>(&v));
    return v;
}
std::string Vm::get_str(Frame& f) {
    if (f.parm_buffer)
        return str_get(*reinterpret_cast<ScriptArray*>(f.locals + next_buffer_parm(*this, f)->offset));
    StrTemp t;
    skipped_optional_ = false;
    step(f, f.object, t.data());
    return str_get(t.a);
}
void Vm::get_struct(Frame& f, void* out, size_t size) {
    std::memset(out, 0, size);
    if (f.parm_buffer) { std::memcpy(out, f.locals + next_buffer_parm(*this, f)->offset, size); return; }
    skipped_optional_ = false;
    step(f, f.object, static_cast<uint8_t*>(out));
}
uint8_t* Vm::get_ref(Frame& f, uint8_t* temp, Property** prop_out) {
    if (f.parm_buffer) {
        Property* p = next_buffer_parm(*this, f);
        if (prop_out) *prop_out = p;
        return f.locals + p->offset;
    }
    prop_addr = nullptr;
    prop = nullptr;
    prop_object = nullptr;
    skipped_optional_ = false;
    step(f, f.object, temp);
    if (prop_addr) lend(prop_object, prop);
    if (prop_addr) lent(prop_object, prop);
    if (prop_out) *prop_out = prop;
    return prop_addr ? prop_addr : temp;
}

[[gnu::cold, gnu::noinline]] static void finish_native_stub(Vm& vm, Frame& f) {
    // ProcessEvent (including timer dispatch) reads the native's own cooked
    // EX_NativeParm stub. Unlike a bytecode callsite, that stub ends in
    // Nothing/EndOfScript in this cook. Do not accept it in caller bytecode.
    if (f.node && f.node->kind == ObjKind::Function &&
        (static_cast<const Function*>(f.node)->func_flags & FUNC_Native) &&
        f.code && f.code == f.node->script.data() &&
        f.ip == f.code_size - 2 && f.ip >= 0 &&
        f.code[f.ip] == EX_Nothing && f.code[f.ip + 1] == EX_EndOfScript) {
        f.ip += 2;
        return;
    }
    vm.fail(&f, "native did not consume all its parameters");
}

void Vm::finish(Frame& f) {
    if (f.parm_buffer) return;
    if (f.ip < f.code_size && f.code[f.ip] == EX_EndFunctionParms) {
        ++f.ip;
        return;
    }
    finish_native_stub(*this, f);
}

// --- object helpers -----------------------------------------------------------
// The VM owns its frames. The object points directly to its frame, with
// a chain only when multiple VMs share the same linked object graph.
void Vm::field_written(Object* owner, const Property* p, bool lent) {
    if (world) world->field_stored(owner, p, lent);
}

StateFrame& Vm::state_of(Object* o) {
    if (world) world->wake(o);  // the caller may give it state code to run
    if (StateFrame* sf = state_frame_of(o)) return *sf;
    StateFrame& sf = states_.try_emplace(o).first->second;
    sf.owner = this;
    sf.next_owner = o->state;
    o->state = &sf;
    return sf;
}

void Vm::forget_state(Object* o) {
    StateFrame** slot = &o->state;
    while (*slot && (*slot)->owner != this) slot = &(*slot)->next_owner;
    if (!*slot) return;
    *slot = (*slot)->next_owner;
    states_.erase(o);
}

namespace {

// Probe bits in the cooked v690 state masks.
constexpr uint64_t kBeginStateProbe = uint64_t{1} << 16;
constexpr uint64_t kEndStateProbe = uint64_t{1} << 17;
constexpr uint64_t kSeePlayerProbe = uint64_t{1} << 40;
constexpr uint64_t kEnemyNotVisibleProbe = uint64_t{1} << 41;
constexpr uint64_t kBumpProbe = uint64_t{1} << 15;
constexpr uint64_t kNotifyBumpProbe = uint64_t{1} << 48;

uint64_t state_probe_mask(const Object* object, const StateFrame& frame) {
    uint64_t mask = object->cls->probe_mask;
    if (frame.state && frame.state != object->cls)
        mask = (mask | frame.state->probe_mask) & frame.state->ignore_mask;
    return mask;
}

bool state_probes(const Object* object, const StateFrame& frame, uint64_t probe) {
    return ((state_probe_mask(object, frame) | frame.enabled_lifecycle_probes) &
            ~frame.disabled_lifecycle_probes & probe) != 0;
}

uint64_t engine_probe_mask(Name event, GameProfile profile) {
    if (event == names().make("BeginState")) return kBeginStateProbe;
    if (event == names().make("EndState")) return kEndStateProbe;
    if (event == names().make("PreBeginPlay")) return uint64_t{1} << 55;
    if (event == names().make("PostBeginPlay")) return uint64_t{1} << 57;
    // The cooked KynapseAIController adds this probe to AIController.
    if (profile == GameProfile::Alice && event == names().make("MayFall")) return uint64_t{1} << 33;
    if (profile == GameProfile::MirrorsEdge) {
        if (event == names().make("SeePlayer")) return kSeePlayerProbe;
        if (event == names().make("EnemyNotVisible")) return kEnemyNotVisibleProbe;
    }
    if (event == names().make("HearNoise")) return uint64_t{1} << 42;
    if (event == names().make("Bump")) return kBumpProbe;
    if (event == names().make("NotifyBump")) return kNotifyBumpProbe;
    return 0;
}

}  // namespace

bool Vm::set_lifecycle_probe(Object* o, Name event, bool enabled) {
    uint64_t mask = engine_probe_mask(event, lk_.profile());
    if (!mask || !o || !o->cls) return false;
    // Enable may only restore probes allowed by the class and current state.
    StateFrame* frame = state_frame_of(o);
    if (!frame) return false;
    StateFrame& st = *frame;
    if (enabled) {
        mask &= state_probe_mask(o, st);
        st.enabled_lifecycle_probes |= mask;
        st.disabled_lifecycle_probes &= ~mask;
    } else {
        st.disabled_lifecycle_probes |= mask;
        st.enabled_lifecycle_probes &= ~mask;
    }
    return true;
}

bool Vm::is_event_probed(const Object* object, Name event) const {
    if (!object || !object->cls) return false;
    const auto* frame = state_frame_of(object);
    const auto mask = engine_probe_mask(event, lk_.profile());
    if (mask == kBumpProbe || mask == kNotifyBumpProbe ||
        mask == kSeePlayerProbe || mask == kEnemyNotVisibleProbe)
        return frame ? state_probes(object, *frame, mask) : (object->cls->probe_mask & mask) != 0;
    return !frame || !mask || state_probes(object, *frame, mask);
}

uint64_t Vm::object_order(const Object* object) const {
    if (!object) return 0;
    if (object->id) return object->id;
    const auto it = std::find_if(created_.begin(), created_.end(),
                                 [object](const auto& p) { return p.get() == object; });
    return (uint64_t(1) << 32) + uint64_t(it - created_.begin());
}

Object* Vm::new_object(Class* cls, Object* outer, Name name, const Object* model, const Property* left_out) {
    if (!cls || !cls->linked || cls->intrinsic) fail(nullptr, "cannot instantiate class");
    auto o = std::make_unique<Object>();
    o->kind = ObjKind::Object;
    o->cls = cls;
    o->outer = outer;
    o->name = name;
    o->archetype = cls->cdo;
    const int32_t size = std::max(cls->props_size, 0);
    o->props = static_cast<uint8_t*>(std::calloc(1, size_t(size > 0 ? size : 1)));
    o->props_size = size;
    if (!model || model->cls != cls || !model->props) model = cls->cdo;
    if (model && model->props) {
        if (left_out) struct_copy_without(cls, o->props, model->props, left_out);
        else if (!copy_slow) struct_copy(cls, o->props, model->props);
        else for (Property* p : cls->all_props) prop_copy(p, o->props + p->offset, model->props + p->offset);
    }
    created_.push_back(std::move(o));
    note_lifetime(created_.back().get());
    return created_.back().get();
}

bool Vm::dies(const Object* o) const {
    return (o->outer && (o->outer->lifetime & kMayDie)) || o->is_a(actor_class_);
}

bool Vm::leaves(const Object* o) const {
    return leaving_spawns_ || (o->outer && (o->outer->lifetime & kMayLeave)) ||
           (o->archetype && (o->archetype->lifetime & kMayLeave)) ||
           // An AI goes with its pawn (World::associate_spawned_controller).
           (o->is_a(controller_class_) && !o->is_a(player_controller_class_));
}

void Vm::note_lifetime(Object* o) {
    if (!lk_.tracks_departures() || !o) return;
    if (!o->id && !(o->lifetime & kMayDie) && dies(o)) {
        // Stores of a reference to this object were not reported until now.
        if (created_.back().get() != o) lk_.stop_listing_actors(o);
        o->lifetime |= kMayDie;
    }
    // The values came from the archetype and point where its own do. An actor
    // leaves with its archetype, so only what that one reported matters.
    const Object* model = o->archetype;
    if (model && ((model->lifetime & kHolder) || lk_.outlives_link(o, model)))
        remember_references(o);
    if (o->id) return note_reference(o, o->outer);
    if ((o->lifetime & kMayLeave) || !leaves(o)) return;
    // Stores of a reference to this object were not reported until now.
    if (created_.back().get() != o) lk_.stop_indexing(o);
    o->lifetime |= kMayLeave;
    may_leave_.push_back(o);
}

void Vm::track_departures() {
    forget_decoded();  // what may leave is known from here on
    actor_class_ = lk_.find_class("Engine.Actor");
    controller_class_ = lk_.find_class("Engine.Controller");
    player_controller_class_ = lk_.find_class("Engine.PlayerController");
    for (const auto& o : created_) {
        const Object* root = script_root(o.get());
        if (root->is_a(actor_class_)) o->lifetime |= kMayDie;
    }
    for (const auto& o : created_) {
        if (!leaves(o.get())) continue;
        o->lifetime |= kMayLeave;
        may_leave_.push_back(o.get());
    }
    for (const auto& o : created_) if (lk_.holds_departing(o.get())) remember_references(o.get());
}

Function* Vm::find_function(Object* self, Name name, bool global_only) const {
    if (perf::on) perf::bump(perf::kFindFunction);
    if (!self || !self->cls) return nullptr;
    return resolve_function(self->cls, global_only ? nullptr : dispatch_state(self), name);
}

Function* Vm::resolve_function(const Class* cls, const State* state, Name name) const {
    const uint64_t key = name_key(name);
    const uint32_t hash = uint32_t(reinterpret_cast<uintptr_t>(cls) >> 4) * 0x9e3779b1u ^
                          uint32_t(reinterpret_cast<uintptr_t>(state) >> 4) * 0x85ebca77u ^
                          (name.index + uint32_t(name.number) * 31u) * 0xc2b2ae3du;
    FunctionCache& e = function_cache_[hash >> 22];
    if (e.cls == cls && e.state == state && e.name == key) return e.fn;
    Function* fn = nullptr;
    for (const Struct* s = state; s && s->kind == ObjKind::State; s = s->super) {
        auto f = static_cast<const State*>(s)->funcs.find(key);
        if (f != static_cast<const State*>(s)->funcs.end()) { fn = f->second; break; }
    }
    if (!fn) fn = lk_.find_function(cls, name);
    e = {cls, state, key, fn};
    return fn;
}

Function* Vm::virtual_function(Frame& f, Object* self, Name name, bool global_only) {
    if (perf::on) perf::bump(perf::kFindFunction);
    if (!self || !self->cls) return nullptr;
    const auto* site = f.code + f.ip - 8;
    const uintptr_t key = reinterpret_cast<uintptr_t>(site);
    auto& e = virtual_cache_[(key ^ (key >> 9) ^ (key >> 18)) & 511];
    const State* state = global_only ? nullptr : dispatch_state(self);
    if (e.site == site && e.target.cls == self->cls && e.target.state == state &&
        e.target.name == name_key(name)) return e.target.fn;
    Function* fn = resolve_function(self->cls, state, name);
    e = {site, {self->cls, state, name_key(name), fn}};
    return fn;
}

Vm::TickTarget Vm::tick_target(Object* self) const {
    if (!self || !self->cls) return {};
    const State* state = dispatch_state(self);
    auto& e = tick_cache_[((reinterpret_cast<uintptr_t>(self->cls) >> 4) ^
                          (reinterpret_cast<uintptr_t>(state) >> 4)) & 127];
    if (e.cls == self->cls && e.state == state) return e.target;
    static const Name tick = names().make("Tick");
    Function* fn = find_function(self, tick);
    // Cooked Engine.Actor.Tick is a void script event, not a native. Only
    // this exact body/signature is safe to omit: no expressions, out parms,
    // owned values, return storage or optional-parameter defaults to process.
    const bool empty = fn && !(fn->func_flags & FUNC_Native) &&
        !fn->return_prop && fn->props_size == 4 && fn->own_props.size() == 1 &&
        fn->own_props[0]->pk == PropKind::Float && fn->own_props[0]->offset == 0 &&
        fn->own_props[0]->array_dim == 1 &&
        fn->own_props[0]->prop_flags == CPF_Parm &&
        fn->script.size() == 3 && fn->script[0] == EX_Return &&
        fn->script[1] == EX_Nothing && fn->script[2] == EX_EndOfScript;
    e = {self->cls, state, {fn, empty}};
    return e.target;
}

namespace {

State* find_state(Object* self, Name state_name) {
    if (!self) return nullptr;
    for (Class* c = self->cls; c; c = c->super_class())
        for (Field* fl = c->children; fl; fl = fl->next)
            if (fl->kind == ObjKind::State && fl->name == state_name) return static_cast<State*>(fl);
    return nullptr;
}

// The class's auto state (STATE_Auto), searched through the class chain.
State* find_auto_state(Object* self) {
    for (Class* c = self->cls; c; c = c->super_class())
        for (Field* fl = c->children; fl; fl = fl->next)
            if (fl->kind == ObjKind::State && (static_cast<State*>(fl)->state_flags & STATE_Auto))
                return static_cast<State*>(fl);
    return nullptr;
}

// Code offset of `label` in one state's label table, -1 when absent.
int32_t state_label_code(const State* s, Name label) {
    if (!s || s->label_table_offset == 0xFFFF || s->script.empty()) return -1;
    for (int32_t at = s->label_table_offset; at + 12 <= int32_t(s->script.size()); at += 12) {
        Name n = mem_name(s->script.data() + at);
        if (n.none()) break;
        if (n == label) return int32_t(mem_u32(s->script.data() + at + 8));
    }
    return -1;
}

}  // namespace

// Fires a state event; the first Name parameter, if any, receives `arg`.
static void fire_state_event(Vm& vm, Object* self, const char* name, Name arg = Name{}) {
    Function* fn = vm.find_function(self, names().make(name));
    if (!fn) return;
    std::vector<uint8_t> parms(size_t(std::max(fn->props_size, 16)), 0);
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Name) {
            std::memcpy(parms.data() + p->offset, &arg, 8);
            break;
        }
    vm.call(self, fn, parms.data());
    for (Property* p : fn->own_props) prop_destroy(p, parms.data() + p->offset);
}

bool Vm::goto_label(Object* self, Name label) {
    StateFrame& sf = state_of(self);
    sf.clear_latent();
    if (!label.none()) {
        for (Struct* s = sf.state; s && s->kind == ObjKind::State; s = s->super) {
            int32_t at = state_label_code(static_cast<State*>(s), label);
            if (at >= 0) {
                sf.node = static_cast<State*>(s);
                sf.code_offset = at;
                sf.replaced();
                return true;
            }
        }
    }
    // A missing label stops state code and clears the old latent action.
    if (sf.code_offset >= 0) {
        sf.code_offset = -1;
        sf.replaced();
    }
    return false;
}

// UObject::GotoState: Auto resolution, EndState/BeginState with preemption,
// and the pushed-state stack unless bKeepStack.
Vm::GotoResult Vm::goto_state_core(Object* self, Name new_state, bool force_events, bool keep_stack) {
    StateFrame& sf = state_of(self);
    static const Name kAuto = names().make("Auto");
    State* node = nullptr;
    if (new_state != kAuto) {
        node = find_state(self, new_state);
    } else if (!(self->cls->state_flags & STATE_Auto)) {
        node = find_auto_state(self);
    }
    if (!node) new_state = Name{};
    else if (new_state == kAuto) new_state = node->name;
    const Name old_name = sf.state ? sf.state->name : Name{};

    if (!keep_stack) {
        if (sf.state && !sf.stack.empty()) pop_state(self, true);
        else sf.stack.clear();
    }
    if (!sf.ending_state && (force_events || (!old_name.none() && new_state != old_name)) &&
        state_probes(self, sf, kEndStateProbe)) {
        sf.state_changed = false;
        struct EndStateScope {
            bool& active;
            explicit EndStateScope(bool& value) : active(value) { active = true; }
            ~EndStateScope() { active = false; }
        } end_state(sf.ending_state);
        fire_state_event(*this, self, "EndState", new_state);
        if (sf.state_changed) return GotoResult::Preempted;
    }
    sf.clear_latent();
    sf.enabled_lifecycle_probes = sf.disabled_lifecycle_probes = 0;
    sf.state = node;
    sf.node = node;
    sf.code_offset = -1;
    sf.replaced();
    const bool begin_enabled = state_probes(self, sf, kBeginStateProbe);
    if (force_events || (!new_state.none() && new_state != old_name && begin_enabled)) {
        sf.state_changed = false;
        if (begin_enabled) fire_state_event(*this, self, "BeginState", old_name);
        if (sf.state_changed) return GotoResult::Preempted;
    }
    if (new_state.none()) return GotoResult::NotFound;
    sf.state_changed = true;
    return GotoResult::Success;
}

// execGotoState: only changes state when the name differs (or events are
// forced), then jumps to the label, Begin by default.
void Vm::goto_state(Object* self, Name state_name, Name label, bool force_events, bool keep_stack) {
    if (!self) return;
    StateFrame& sf = state_of(self);
    const Name current = sf.state ? sf.state->name : Name{};
    GotoResult r = GotoResult::Success;
    if (state_name != current || force_events) r = goto_state_core(self, state_name, force_events, keep_stack);
    static const Name kBegin = names().make("Begin");
    static const Name kAuto = names().make("Auto");
    if (r == GotoResult::Success) {
        if (!goto_label(self, label.none() ? kBegin : label) && !label.none())
            log_.push_back(self->path() + ": GotoState " + names().str(state_name) + " " +
                           names().str(label) + ": label not found");
    } else if (r == GotoResult::NotFound && !state_name.none() && state_name != kAuto) {
        log_.push_back(self->path() + ": GotoState " + names().str(state_name) + ": state not found");
    }
}

void Vm::push_state(Object* self, Name state_name, Name label) {
    if (!self) return;
    StateFrame& sf = state_of(self);
    State* target = find_state(self, state_name);
    if (!target) {
        log_.push_back(self->path() + ": PushState to unknown state " + names().str(state_name));
        return;
    }
    bool already = sf.state == target;
    for (const PushedState& e : sf.stack) already |= e.state == target;
    if (already) {
        log_.push_back(self->path() + ": attempt to push state " + names().str(state_name) +
                       " that is already on the state stack");
        return;
    }
    fire_state_event(*this, self, "PausedState");
    // PC 0x0114eb60 keeps the live code pointer: the state goes on after the
    // call that pushed, it does not make that call again.
    sf.stack.push_back({sf.state, sf.node, sf.running_ip ? *sf.running_ip : sf.code_offset});
    sf.enabled_lifecycle_probes = sf.disabled_lifecycle_probes = 0;
    sf.state = target;
    sf.node = target;
    sf.code_offset = -1;
    sf.clear_latent();
    sf.replaced();
    fire_state_event(*this, self, "PushedState");
    static const Name kBegin = names().make("Begin");
    goto_label(self, label.none() ? kBegin : label);
}

void Vm::pop_state(Object* self, bool pop_all) {
    if (!self) return;
    StateFrame& sf = state_of(self);
    if (!sf.state || sf.stack.empty()) {
        log_.push_back(self->path() + ": PopState without a valid state stack");
        return;
    }
    size_t popped = 0;
    while (!sf.stack.empty() && (pop_all || popped == 0)) {
        fire_state_event(*this, self, "PoppedState");
        if (sf.stack.empty()) break;
        PushedState top = sf.stack.back();
        sf.stack.pop_back();
        sf.enabled_lifecycle_probes = sf.disabled_lifecycle_probes = 0;
        sf.state = top.state;
        sf.node = top.node;
        sf.code_offset = top.code_offset;
        sf.clear_latent();
        sf.replaced();
        ++popped;
        fire_state_event(*this, self, "ContinuedState");
    }
}

// AActor::ProcessState: poll the latent action, then run state code until a
// new latent action, Stop or the end of the code. Limit transitions to new
// execution nodes to four per call. Labels in the same node can keep running.
void Vm::process_state(Object* self, float dt) {
    StateFrame* frame = state_frame_of(self);
    if (!frame) return;
    ++world_touches;
    StateFrame& sf = *frame;
    if (!sf.node || sf.code_offset < 0) return;
    perf::RootZone<perf::RootScript> root;
    if (sf.latent) {
        if (!sf.latent(dt)) return;
        sf.clear_latent();
    }
#ifndef __vita__
    script_profile::Invocation profile_state(sf.node, self, nullptr, script_profile::Invocation::Kind::State);
    script_profile::Dispatch dispatch(sf.node);
#else
    perf::ExclusiveZone dispatch(perf::kVmDispatch);
#endif
    int resyncs = 0;
    for (int guard = 0; guard < 1000000; ++guard) {
        if (sf.latent || !sf.node || sf.code_offset < 0) return;
        Frame f;
        if (perf::on) perf::bump(perf::kVmFrames);
        bind_code(f, sf.node);
        f.operand_width = uint8_t(script_ptr_size(sf.node));
        f.object = self;
        f.ip = sf.code_offset;
        f.locals = state_scratch_;  // no state locals in this game (no EX_StateVariable)
        if (f.ip >= f.code_size) { sf.code_offset = -1; return; }
        const uint8_t t = f.code[f.ip];
        if (t == EX_EndOfScript || t == EX_Return) { sf.code_offset = -1; return; }
        const uint32_t e = sf.epoch;
        Frame* saved = state_frame_;
        state_frame_ = &f;
        sf.running_ip = &f.ip;
        try {
            step(f, self, discard_);
        } catch (...) {
            state_frame_ = saved;
            sf.running_ip = nullptr;
            throw;
        }
        state_frame_ = saved;
        sf.running_ip = nullptr;
        if (sf.epoch != e) {
            if (sf.node != f.node && ++resyncs > 4) return;
            continue;
        }
        sf.code_offset = f.ip >= f.code_size ? -1 : f.ip;
    }
    fail(nullptr, "state code did not yield: " + self->path());
}

// --- calls ------------------------------------------------------------------
void Vm::call(Object* self, Function* fn, uint8_t* parms, bool native_buffer) {
    perf::RootZone<perf::RootScript> root;
    if (!fn) fail(nullptr, "call: null function");
    fold_steps();
    if (!retired_.empty() && depth_ == 0 && !state_frame_) free_retired();
    if (depth_ == 0 && !state_frame_) ++world_touches;
#ifdef AMR_FIGHT_DIAGNOSTICS
    if (!pc_script(fn)) {
        trace_lock_dispatch(world, self, fn);
        trace_breakable_dispatch(world, self, fn);
    }
#endif
    ++stats_.calls;
    if (perf::on) perf::bump(perf::kVmCalls);
    if (fn->func_flags & FUNC_Native) {
        NativeFn nf = native_of(fn);
        if (!nf) {
            missing_native(nullptr, fn);
            if (auto* p = fn->return_prop) zero_result(p, 0, parms + p->offset);
            return;
        }
        Frame f;
        if (perf::on) perf::bump(perf::kVmFrames);
        f.node = fn;
        f.operand_width = uint8_t(script_ptr_size(fn));
        f.object = self;
        f.locals = parms;
        OutList nouts(fn->has_out_parms ? fn->own_props.size() : 0);
        if (fn->has_out_parms) {
            for (Property* p : fn->own_props)
                if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) && !(p->prop_flags & CPF_ReturnParm))
                    nouts.push(p, parms + p->offset);
            f.out_parms = nouts.head();
        }
        if (!native_buffer && !fn->script.empty()) {
            // UE3 runs natives from ProcessEvent over their EX_NativeParm body.
            f.code = fn->script.data();
            f.code_size = int32_t(fn->script.size());
        } else {
            f.parm_buffer = true;
        }
        uint8_t* ret = fn->return_prop ? parms + fn->return_prop->offset : nullptr;
        ++stats_.native_calls;
        if (perf::on) perf::bump(perf::kNativeCalls);
        run_native(fn, nf, f, self, ret);
        return;
    }
#ifndef __vita__
    script_profile::Invocation profile_call(fn, self);
#endif
    auto call_scope = perf::make_call_scope(fn, [fn] { return fn->path(); });
    Frame f;
    if (perf::on) perf::bump(perf::kVmFrames);
    bind_code(f, fn);
    f.operand_width = uint8_t(script_ptr_size(fn));
    f.object = self;
    f.locals = parms;
    // Out parameters of an event write into the caller's buffer itself.
    OutList outs(fn->has_out_parms ? fn->own_props.size() : 0);
    if (fn->has_out_parms) {
        for (Property* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) && !(p->prop_flags & CPF_ReturnParm))
                outs.push(p, parms + p->offset);
        f.out_parms = outs.head();
    }
    // Optional parameters given by host code count as passed; skip their
    // default-value prologue.
    while (f.ip < f.code_size && f.code[f.ip] == EX_DefaultParmValue) {
        ++f.ip;
        uint16_t skip = read_u16(f);
        f.ip += skip;
    }
    uint8_t* ret = fn->return_prop ? parms + fn->return_prop->offset : nullptr;
    if (++depth_ > kMaxDepth) { --depth_; fail(&f, "script recursion limit"); }
    stats_.max_depth = std::max(stats_.max_depth, depth_);
    try {
        process_internal(f, ret);
    } catch (...) {
        --depth_;
        throw;
    }
#ifndef ME_VITA
    if (trace_) trace_call(fn, self, parms, ret);
#endif
    --depth_;
}

void Vm::call_native(Frame& caller, Object* self, Function* fn, uint8_t* result) {
    NativeFn nf = native_of(fn);
    if (!nf) {
        missing_native(&caller, fn);
        return answer_nothing(caller, self, fn, result);
    }
    ++stats_.native_calls;
    if (!(fn->func_flags & FUNC_Still)) ++world_touches;
    if (perf::on) perf::bump(perf::kNativeCalls);
    // Natives read their parameters from the caller's code, evaluated in the
    // caller's context (caller.object); `self` is the object the call targets.
    run_native(fn, nf, caller, self, result);
    skipped_optional_ = false;  // a native takes the mark of its own arguments away (0x00ef7282)
}

// An argument that the function does not take.
void Vm::surplus_argument(Frame& caller, Object* self, Function* fn, int argument) {
    // GotoState does not unwind an already running body. A
    // subsequent virtual call is resolved in the new state, but
    // the call site still emits the lexical state's arguments
    // (e.g. PlayerSlide -> PlayerWalking UpdateAccel). Evaluate
    // surplus actuals with their original types, not the live
    // function's return slot or unrelated locals.
    Property* discarded = nullptr;
    const auto* lexical = caller.node && caller.node->outer &&
        caller.node->outer->kind == ObjKind::State && caller.object == self
        ? static_cast<const State*>(caller.node->outer) : nullptr;
    if (lexical && lexical != dispatch_state(self)) {
        const auto* prototype = resolve_function(self->cls, lexical, fn->name);
        int index = 0;
        if (prototype && prototype != fn)
            for (auto* property : prototype->own_props)
                if ((property->prop_flags & CPF_Parm) &&
                    !(property->prop_flags & CPF_ReturnParm) && index++ == argument) {
                    discarded = property;
                    break;
                }
    }
    if (!discarded) fail(&caller, "too many arguments to " + fn->path());
    Temp unused(discarded, discarded->size());
    step(caller, caller.object, unused.data());
}

void Vm::default_locals(const Function* fn, uint8_t* locals) {
    for (Property* lp : fn->own_props) {
        if ((lp->prop_flags & CPF_Parm) || lp->pk != PropKind::Struct || !lp->ref) continue;
        auto* ss = static_cast<ScriptStruct*>(lp->ref);
        if (!ss->defaults.empty())
            for (int32_t i = 0; i < lp->array_dim; ++i)
                struct_copy(ss, locals + lp->offset + i * lp->elem_size, ss->defaults.data());
    }
}

void Vm::call_function(Frame& caller, Object* self, Function* fn, uint8_t* result) {
#ifdef AMR_FIGHT_DIAGNOSTICS
    if (!pc_script(fn)) {
        trace_lock_dispatch(world, self, fn);
        trace_breakable_dispatch(world, self, fn);
    }
#endif
    ++stats_.calls;
    if (perf::on) perf::bump(perf::kVmCalls);
    if (fn->func_flags & FUNC_Native) {
        call_native(caller, self, fn, result);
        return;
    }
#ifndef __vita__
    script_profile::Invocation profile_call(fn, self, caller.node);
#endif
    if (!(fn->func_flags & FUNC_Defined) || fn->script.empty()) {
        // Declared but no body: evaluate and discard each argument in a fresh
        // buffer typed by the callee's parameter, zero the result.
        size_t pi = 0;
        while (caller.ip < caller.code_size && caller.code[caller.ip] != EX_EndFunctionParms) {
            Property* p = nullptr;
            while (pi < fn->own_props.size() && !p) {
                Property* c = fn->own_props[pi++];
                if ((c->prop_flags & CPF_Parm) && !(c->prop_flags & CPF_ReturnParm)) p = c;
            }
            Temp arg(p, p ? p->size() : 1024);
            step(caller, caller.object, arg.data());
        }
        ++caller.ip;
        if (result && fn->return_prop) zero_result(fn->return_prop, 0, result);
        return;
    }
    auto call_scope = perf::make_call_scope(fn, [fn] { return fn->path(); });
    uint8_t* locals = alloc_locals(fn->props_size);
    Frame nf;
    if (perf::on) perf::bump(perf::kVmFrames);
    bind_code(nf, fn);
    nf.operand_width = uint8_t(script_ptr_size(fn));
    nf.object = self;
    nf.locals = locals;
    nf.prev = &caller;
    OutList outs(fn->has_out_parms ? fn->own_props.size() : 0);
    size_t pi = 0;
    auto next_parm = [&]() -> Property* {
        while (pi < fn->own_props.size()) {
            Property* p = fn->own_props[pi++];
            if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm)) return p;
        }
        return nullptr;
    };
    try {
        Property* p = nullptr;
        int argument = 0;
        while (caller.ip < caller.code_size && caller.code[caller.ip] != EX_EndFunctionParms) {
            p = next_parm();
            if (!p) {
                surplus_argument(caller, self, fn, argument);
                ++argument;
                continue;
            }
            ++argument;
            skipped_optional_ = false;
            uint8_t* cur = nullptr;
            if (p->prop_flags & CPF_OutParm) {
                prop_addr = nullptr;
                prop_object = nullptr;
                Temp t(p, p->size());
                step(caller, caller.object, t.data());
                // GPropAddr may be null for skipped optional out parms: use the local slot.
                cur = prop_addr ? prop_addr : locals + p->offset;
                if (prop_addr) lend(prop_object, p);
                else prop_copy(p, locals + p->offset, t.data());
                if (prop_addr) lent(prop_object, prop);
                outs.push(p, cur);
            } else {
                cur = locals + p->offset;
                step(caller, caller.object, cur);
            }
            if (p->prop_flags & CPF_OptionalParm) {
                if (skipped_optional_ && p->pk == PropKind::Struct && p->ref) {
                    auto* ss = static_cast<ScriptStruct*>(p->ref);
                    if (!ss->defaults.empty()) struct_copy(ss, cur, ss->defaults.data());
                }
                // Run (or skip) this parameter's EX_DefaultParmValue in the callee.
                step(nf, self, cur);
            }
        }
        ++caller.ip;  // EX_EndFunctionParms
        // Optional parameters not written at all in the call.
        for (p = next_parm(); p && (p->prop_flags & CPF_OptionalParm); p = next_parm()) {
            if (p->prop_flags & CPF_ReturnParm) break;
            if (p->prop_flags & CPF_OutParm) outs.push(p, locals + p->offset);
            skipped_optional_ = true;
            step(nf, self, locals + p->offset);
        }
        if (fn->has_out_parms) nf.out_parms = outs.head();
        // Local structs with defaults.
        if (fn->func_flags & FUNC_HasDefaults) default_locals(fn, locals);
        struct DepthGuard {
            int& d;
            explicit DepthGuard(int& x) : d(x) { ++d; }
            ~DepthGuard() { --d; }
        } guard(depth_);
        if (depth_ > kMaxDepth) fail(&nf, "script recursion limit");
        stats_.max_depth = std::max(stats_.max_depth, depth_);
        process_internal(nf, result);
    } catch (...) {
        free_locals(locals, fn->props_size);
        throw;
    }
#ifndef ME_VITA
    if (trace_) trace_call(fn, self, locals, result);
#endif
    if (fn->has_owning_locals) {
        for (Property* lp : fn->own_props) {
            if ((lp->prop_flags & CPF_OutParm) && !(lp->prop_flags & CPF_OptionalParm)) continue;
            if (lp->prop_flags & CPF_ReturnParm) continue;
            if (prop_requires_destroy(lp)) prop_destroy(lp, locals + lp->offset);
        }
    }
    free_locals(locals, fn->props_size);
    skipped_optional_ = false;
}

void Vm::process_internal(Frame& f, uint8_t* result) {
    if (!perf::exclusive_on && !static_cast<Function*>(f.node)->fast_body && !me_fast_paths_pending_)
        return interpret_body(f, result);
#ifndef __vita__
    script_profile::Dispatch dispatch(f.node);
#else
    perf::ExclusiveZone dispatch(perf::kVmDispatch);
#endif
    if (me_fast_paths_pending_) configure_fast_paths(VmFastPath::On);
    auto* fn = static_cast<Function*>(f.node);
    if (fn->fast_body && fast_path_mode_ != VmFastPath::Off) {
        const auto& body = fast_bodies_[fn->fast_body];
        if (body.fn == fn && eligible_fast_body(body, f)) {
            if (fast_path_mode_ == VmFastPath::Check && !fast_path_replay_)
                check_fast_body(body, f, result);
            else
                execute_fast_body(body, f, result);
            return;
        }
    }
    interpret_body(f, result);
}

void Vm::interpret_body(Frame& f, uint8_t* result) {
    if (f.raw) {
#ifndef ME_VITA
        if (f.operand_width != 4) return run_body<8>(f, result);
#endif
        return run_body<4>(f, result);
    }
    while (f.ip < f.code_size) {
        uint8_t t = f.code[f.ip];
        if (t == EX_Return) {
            ++f.ip;
            // The void epilogue is a single no-op expression.
            if (f.ip < f.code_size && f.code[f.ip] == EX_Nothing &&
                (result || !static_cast<Function*>(f.node)->return_prop)) {
                if (!result) std::memset(discard_, 0, 16);
                ++f.ip;
                ++stats_.steps;
                return;
            }
            if (result) {
                step(f, f.object, result);
            } else {
                Property* rp = static_cast<Function*>(f.node)->return_prop;
                std::memset(discard_, 0, rp ? size_t(rp->size()) : 16);
                step(f, f.object, discard_);
                if (rp) prop_destroy(rp, discard_);
            }
            return;
        }
        // The statement loop has already fetched this opcode. Avoid a
        // second dispatch for branches and dispatch native conditions directly.
        if (t == EX_JumpIfNot) {
            ++f.ip;
            ++stats_.steps;
            const auto target = read_u16(f);
            uint32_t value = 0;
            if (f.ip < f.code_size && f.code[f.ip] >= EX_ExtendedNative) {
                ++stats_.steps;
                ++f.ip;
                step_native(f, f.object, reinterpret_cast<uint8_t*>(&value));
            } else {
                step(f, f.object, reinterpret_cast<uint8_t*>(&value));
            }
            if (!value) f.ip = target;
            continue;
        }
        if (t == EX_EndOfScript) return;
        if (t == EX_EndFunctionParms) fail(&f, "stray EX_EndFunctionParms at statement level");
        step(f, f.object, discard_);
    }
}

// --- the interpreter ----------------------------------------------------------
void Vm::zero_result(Property* p, uint8_t kind, uint8_t* result) {
    if (!result) return;
    if (p) {
        prop_destroy(p, result);
        std::memset(result, 0, size_t(p->size()));
        return;
    }
    int32_t n = 0;
    switch (kind) {
    case 1: n = 1; break;
    case 2: case 3: case 4: n = 4; break;
    case 5: n = P; break;
    case 6: n = 8; break;
    case 7: n = (P + 8 + P - 1) / P * P; break;
    case 8: n = 2 * P; break;
    case 11: case 12: n = 12; break;
    case 13: {
        auto* a = reinterpret_cast<ScriptArray*>(result);
        array_free(*a);
        n = int32_t(sizeof(ScriptArray));
        break;
    }
    default: n = 0; break;
    }
    std::memset(result, 0, size_t(n));
}

// Keep vector temporaries and floating-point saves off every variable read.
// Reuse the consumed token so this tail call fits the four ARM argument registers.
void Vm::step_native(Frame& f, Object* ctx, uint8_t* result) {
    const uint8_t t = f.script()[f.ip - 1];
    int idx = t;
    if (t < EX_FirstNative) {
        if (f.ip >= f.code_size) fail(&f, "code overrun");
        idx = ((t - EX_ExtendedNative) << 8) | f.code[f.ip++];
    }
    NativeFn nf = idx < int(by_index_.size()) ? by_index_[size_t(idx)] : nullptr;
    if (!nf) return missing_indexed_native(f, ctx, idx, result);
    ++stats_.native_calls;
    const bool profiling = perf::on;
    if (profiling) perf::bump(perf::kNativeCalls);
    if (!profiling && !perf::exclusive_on) {
        const int inline_op = static_cast<int>(inline_core_by_index_[size_t(idx)]);
        switch (inline_op) {
        case static_cast<int>(CoreOp::None):
            nf(*this, f, ctx, result);
            skipped_optional_ = false;
            return;
        case static_cast<int>(CoreOp::Not_PreBool): core_op::Not_PreBool(*this, f, result); return;
        case static_cast<int>(CoreOp::AndAnd_BoolBool): core_op::AndAnd_BoolBool(*this, f, result); return;
        case static_cast<int>(CoreOp::OrOr_BoolBool): core_op::OrOr_BoolBool(*this, f, result); return;
        case static_cast<int>(CoreOp::Greater_FloatFloat): core_op::Greater_FloatFloat(*this, f, result); return;
        case static_cast<int>(CoreOp::Less_FloatFloat): core_op::Less_FloatFloat(*this, f, result); return;
        case static_cast<int>(CoreOp::LessEqual_FloatFloat): core_op::LessEqual_FloatFloat(*this, f, result); return;
        case static_cast<int>(CoreOp::GreaterEqual_FloatFloat): core_op::GreaterEqual_FloatFloat(*this, f, result); return;
        case static_cast<int>(CoreOp::EqualEqual_ObjectObject): core_op::EqualEqual_ObjectObject(*this, f, result); return;
        case static_cast<int>(CoreOp::NotEqual_ObjectObject): core_op::NotEqual_ObjectObject(*this, f, result); return;
        case static_cast<int>(CoreOp::VSize): core_op::VSize(*this, f, result); return;
        case InlineMultiplyFloat: {
            const float a = get_float(f);
            const float b = get_float(f);
            finish(f);
            if (result) put_float(result, a * b);
            return;
        }
        case InlineAddFloat: {
            const float a = get_float(f);
            const float b = get_float(f);
            finish(f);
            if (result) put_float(result, a + b);
            return;
        }
        case InlineSubtractFloat: {
            const float a = get_float(f);
            const float b = get_float(f);
            finish(f);
            if (result) put_float(result, a - b);
            return;
        }
        case InlineEqualFloat: {
            const float a = get_float(f);
            const float b = get_float(f);
            finish(f);
            if (result) put_bool(result, a == b);
            return;
        }
        case InlineNotEqualFloat: {
            const float a = get_float(f);
            const float b = get_float(f);
            finish(f);
            if (result) put_bool(result, a != b);
            return;
        }
        case InlineEqualInt: {
            const int32_t a = get_int(f);
            const int32_t b = get_int(f);
            finish(f);
            if (result) put_bool(result, a == b);
            return;
        }
        case InlineNotEqualInt: {
            const int32_t a = get_int(f);
            const int32_t b = get_int(f);
            finish(f);
            if (result) put_bool(result, a != b);
            return;
        }
        case InlineGreaterInt: {
            const int32_t a = get_int(f);
            const int32_t b = get_int(f);
            finish(f);
            if (result) put_bool(result, a > b);
            return;
        }
        case InlineLessInt: {
            const int32_t a = get_int(f);
            const int32_t b = get_int(f);
            finish(f);
            if (result) put_bool(result, a < b);
            return;
        }
        case InlineLessEqualInt: {
            const int32_t a = get_int(f);
            const int32_t b = get_int(f);
            finish(f);
            if (result) put_bool(result, a <= b);
            return;
        }
        case InlineGreaterEqualInt: {
            const int32_t a = get_int(f);
            const int32_t b = get_int(f);
            finish(f);
            if (result) put_bool(result, a >= b);
            return;
        }
        case InlineMultiplyEqualFloat:
        case InlineAddEqualFloat:
        case InlineSubtractEqualFloat: {
            float temp = 0;
            float* a = reinterpret_cast<float*>(get_ref(f, reinterpret_cast<uint8_t*>(&temp)));
            const float b = get_float(f);
            finish(f);
            if (inline_op == InlineMultiplyEqualFloat) *a *= b;
            else if (inline_op == InlineAddEqualFloat) *a += b;
            else *a -= b;
            if (result) put_float(result, *a);
            return;
        }
        case InlineAddVector:
        case InlineSubtractVector:
        case InlineMultiplyVector: {
            const Vec3 a = inline_vec(*this, f);
            const Vec3 b = inline_vec(*this, f);
            finish(f);
            if (!result) return;
            if (inline_op == InlineAddVector)
                put_vec(result, Vec3{a.x + b.x, a.y + b.y, a.z + b.z});
            else if (inline_op == InlineSubtractVector)
                put_vec(result, Vec3{a.x - b.x, a.y - b.y, a.z - b.z});
            else
                put_vec(result, Vec3{a.x * b.x, a.y * b.y, a.z * b.z});
            return;
        }
        case InlineMultiplyVectorFloat: {
            const Vec3 a = inline_vec(*this, f);
            const float b = get_float(f);
            finish(f);
            if (result) put_vec(result, Vec3{a.x * b, a.y * b, a.z * b});
            return;
        }
        case InlineMultiplyFloatVector: {
            const float a = get_float(f);
            const Vec3 b = inline_vec(*this, f);
            finish(f);
            if (result) put_vec(result, Vec3{b.x * a, b.y * a, b.z * a});
            return;
        }
        case InlineEqualBool: {
            const bool a = get_bool(f);
            const bool b = get_bool(f);
            finish(f);
            if (result) put_bool(result, a == b);
            return;
        }
        case InlineNotEqualBool: {
            const bool a = get_bool(f);
            const bool b = get_bool(f);
            finish(f);
            if (result) put_bool(result, a != b);
            return;
        }
        case InlineSubtractPreFloat: {
            const float a = get_float(f);
            finish(f);
            if (result) put_float(result, -a);
            return;
        }
        case InlineAbs: {
            const float a = get_float(f);
            finish(f);
            if (result) put_float(result, std::fabs(a));
            return;
        }
        case InlineSquare: {
            const float a = get_float(f);
            finish(f);
            if (result) put_float(result, a * a);
            return;
        }
        }
    }
    const Function* nfn = idx < int(native_fn_by_index_.size())
                              ? native_fn_by_index_[size_t(idx)]
                              : static_cast<const Function*>(f.node);
    run_native(nfn, nf, f, ctx, result);
    skipped_optional_ = false;
}

void Vm::step(Frame& f, Object* ctx, uint8_t* result) {
    if (f.raw) return run_any(f, ctx, result);
    if (f.ip >= f.code_size) fail(&f, "ran past the end of the code");
    ++stats_.steps;
    const uint8_t t = f.code[f.ip++];
    if (t >= EX_ExtendedNative) return step_native(f, ctx, result);
    step_token(f, ctx, t, result);
}

void Vm::step_token(Frame& f, Object* ctx, uint8_t t, uint8_t* result) {
    switch (t) {
    case EX_LocalVariable: {
        Property* p = prop_at(f);
        prop = p;
        prop_addr = f.locals + p->offset;
        prop_object = nullptr;
        if (result) copy_var(p, result, prop_addr);
        return;
    }
    case EX_InstanceVariable: {
        Property* p = prop_at(f);
        if (!ctx) fail(&f, "instance variable on an object without storage");
        prop = p;
        // Core.Object's intrinsic fields live in the header.
        switch (p->header) {
        case HeaderProperty::Class: prop_addr = reinterpret_cast<uint8_t*>(&ctx->cls); break;
        case HeaderProperty::Name: prop_addr = reinterpret_cast<uint8_t*>(&ctx->name); break;
        case HeaderProperty::Outer: prop_addr = reinterpret_cast<uint8_t*>(&ctx->outer); break;
        case HeaderProperty::Unlinked: prop_addr = unlinked_instance_operand(f, ctx, p); break;
        case HeaderProperty::None:
            if (!ctx->props) fail(&f, "instance variable on an object without storage");
            prop_addr = checked_prop_addr(ctx, p);
            break;
        }
        prop_object = prop_addr ? ctx : nullptr;
        // Observe the array before DynArrayElement / StructMember replaces prop.
        // Native references and out arguments can also supply a result buffer.
        if (p->pk == PropKind::Array && p->name == output_links_name_) ++output_links_epoch_;
        if (result) {
            if (prop_addr) copy_var(p, result, prop_addr);
            else zero_result(p, 0, result);
        }
        return;
    }
    case EX_LocalOutVariable: {
        Property* p = prop_at(f);
        OutParm* o = f.out_parms;
        while (o && o->prop != p) o = o->next;
        prop = p;
        prop_addr = o ? o->addr : f.locals + p->offset;
        prop_object = nullptr;
        if (result) copy_var(p, result, prop_addr);
        return;
    }
    case EX_StateVariable: fail(&f, "EX_StateVariable is not implemented");
    case EX_BoolVariable: {
        prop_addr = nullptr;
        step(f, ctx, nullptr);
        if (result) put_bool(result, prop_addr && prop ? bool_get(prop, prop_addr) : false);
        return;
    }
    case EX_Let:
    case EX_LetDelegate: {
        prop_addr = nullptr;
        prop = nullptr;
        length_target_ = nullptr;
        step(f, ctx, nullptr);
        if (length_target_) {
            assign_length(f, ctx);
            return;
        }
        uint8_t* var = prop_addr;
        Property* let_prop = prop;
        Object* let_owner = prop_object;
        if (!var) {
            missing_assignment(f, ctx);
            return;
        }
        step(f, ctx, var);
        if (let_owner) note_store(let_owner, let_prop, var);
        wrote(let_owner, let_prop);
        if (let_prop && (let_prop->pk == PropKind::Object || let_prop->pk == PropKind::Component))
            note_collision_write(let_prop);
        return;
    }
    case EX_LetBool: {
        prop_addr = nullptr;
        prop = nullptr;
        prop_object = nullptr;
        step(f, ctx, nullptr);
        uint8_t* var = prop_addr;
        Property* vp = prop;
        Object* owner = prop_object;
        uint32_t v = 0;
        step(f, ctx, reinterpret_cast<uint8_t*>(&v));
        if (var && vp && vp->pk == PropKind::Bool) {
            bool_set(vp, var, v != 0);
            wrote(owner, vp);
            note_collision_write(vp);
        } else if (!var) warn(f, "bool assignment through None");
        return;
    }
    case EX_Jump: f.ip = read_u16(f); return;
    case EX_JumpIfNot: {
        uint16_t off = read_u16(f);
        uint32_t v = 0;
        step(f, ctx, reinterpret_cast<uint8_t*>(&v));
        if (!v) f.ip = off;
        return;
    }
    case EX_Nothing:
    case EX_EndParmValue:
        return;
    case EX_Stop:
        f.ip = f.code_size;
        return;
    case EX_EndFunctionParms:
        // A native reading an omitted trailing optional parameter lands here:
        // stay on the token (P_FINISH consumes it) and keep the default.
        --f.ip;
        skipped_optional_ = true;
        prop_object = nullptr;
        return;
    case EX_Return: fail(&f, "EX_Return inside an expression");
    case EX_ReturnNothing:
    case EX_EatReturnValue:
        step_cold(f, ctx, t, result); return;
    case EX_Self: if (result) put_object(result, ctx); return;
    case EX_IntConst: if (result) put_int(result, mem_i32(f.code + f.ip)); f.ip += 4; return;
    case EX_FloatConst: if (result) put_float(result, mem_f32(f.code + f.ip)); f.ip += 4; return;
    case EX_ByteConst:
    case EX_IntConstByte: {
        uint8_t b = f.code[f.ip++];
        if (result) {
            if (t == EX_ByteConst) put_byte(result, b);
            else put_int(result, b);
        }
        return;
    }
    case EX_IntZero: if (result) put_int(result, 0); return;
    case EX_IntOne: if (result) put_int(result, 1); return;
    case EX_True: if (result) put_bool(result, true); return;
    case EX_False: if (result) put_bool(result, false); return;
    case EX_NoObject: if (result) put_object(result, nullptr); return;
    case EX_StringConst:
    case EX_UnicodeStringConst:
        step_cold(f, ctx, t, result); return;
    case EX_ObjectConst: { Object* o = obj_at(f); if (result) put_object(result, o); return; }
    case EX_NameConst: { Name n = name_at(f); if (result) put_name(result, n); return; }
    case EX_Skip: {
        read_u16(f);  // used only by natives that short-circuit
        step(f, ctx, result);
        return;
    }
    case EX_Context:
    case EX_ClassContext: {
        Object* nc = nullptr;
        const int32_t receiver_ip = f.ip;
        prop = nullptr;
        step(f, ctx, reinterpret_cast<uint8_t*>(&nc));
        if (t == EX_ClassContext && nc && nc->kind != ObjKind::Class) fail(&f, "class context is not a class");
        if (nc) {
            f.ip += pc_script(f.node) ? 4 : 2 + Linker::kScriptPtrSize + 1;
            step(f, t == EX_ClassContext ? static_cast<Class*>(nc)->cdo : nc, result);
        } else {
            none_context(f, result, receiver_ip);
        }
        return;
    }
    case EX_DynArrayLength: {
        prop = nullptr;
        prop_addr = nullptr;
        step(f, ctx, nullptr);
        if (!prop_addr || !prop || prop->pk != PropKind::Array) {
            // The assignment RHS is an Int, never an owning array value.
            prop = nullptr;
            prop_addr = nullptr;
            if (result) put_int(result, 0);
            return;
        }
        auto* arr = reinterpret_cast<ScriptArray*>(prop_addr);
        if (result) put_int(result, arr->num);
        else {
            length_target_ = arr;
            length_inner_ = static_cast<Property*>(prop->ref);
        }
        return;
    }
    case EX_StructMember: {
        Property* member = prop_at(f);
        Object* st = obj_at(f);
        uint8_t copy = f.code[f.ip++];
        ++f.ip;  // struct will be modified (replication only)
        if (!st || st->kind != ObjKind::ScriptStruct) fail(&f, "struct member of a non-struct");
        auto* ss = static_cast<Struct*>(st);
        if (copy) {
            copy_struct_member(f, ctx, result, ss, member);
            return;
        }
        prop_addr = nullptr;
        {
            MemberBase base(*this, f.code[f.ip]);
            step(f, ctx, nullptr);
        }
        prop = member;
        if (prop_addr) prop_addr += member->offset;
        if (result) {
            if (prop_addr) prop_copy(member, result, prop_addr);
            else zero_result(member, 0, result);
        }
        return;
    }
    case EX_Conditional: {
        uint32_t c = 0;
        step(f, ctx, reinterpret_cast<uint8_t*>(&c));
        uint16_t skip1 = read_u16(f);
        if (c) {
            step(f, ctx, result);
            uint16_t skip2 = read_u16(f);
            f.ip += skip2;
        } else {
            f.ip += skip1;
            read_u16(f);
            step(f, ctx, result);
        }
        return;
    }
    case EX_Switch:
    case EX_Case:
        step_cold(f, ctx, t, result); return;
    case EX_PrimitiveCast: {
        uint8_t kind = f.code[f.ip++];
        // Enum comparisons dominate primitive casts in PC gameplay code.
        if (kind == 0x3A) {
            uint8_t value = 0;
            if (f.ip + 2 <= f.code_size && f.code[f.ip] == EX_ByteConst) {
                ++stats_.steps;
                value = f.code[f.ip + 1];
                f.ip += 2;
            } else {
                step(f, ctx, &value);
            }
            if (result) put_int(result, value);
            return;
        }
        primitive_cast(f, ctx, kind, result);
        return;
    }
    case EX_DynamicCast:
    case EX_MetaCast: {
        Object* cls = obj_at(f);
        Object* o = nullptr;
        step(f, ctx, reinterpret_cast<uint8_t*>(&o));
        bool ok = false;
        if (o && cls && cls->kind == ObjKind::Class) {
            if (t == EX_DynamicCast) ok = dynamic_cast_matches(o, static_cast<Class*>(cls));
            else if (o->kind == ObjKind::Class)
                for (Class* c = static_cast<Class*>(o); c; c = c->super_class())
                    if (c == cls) { ok = true; break; }
        }
        if (result) put_object(result, ok ? o : nullptr);
        return;
    }
    case EX_StructCmpEq:
    case EX_StructCmpNe:
        step_cold(f, ctx, t, result); return;
    case EX_VirtualFunction:
    case EX_GlobalFunction: {
        Name n = name_at(f);
        Function* fn = virtual_function(f, ctx, n, t == EX_GlobalFunction);
        if (!fn) missing_virtual(f, ctx, n);
        call_function(f, ctx, fn, result);
        return;
    }
    case EX_FinalFunction: {
        Object* o = obj_at(f);
        if (!o || o->kind != ObjKind::Function) fail(&f, "final call target is not a function");
        call_function(f, ctx, static_cast<Function*>(o), result);
        return;
    }
    case EX_DefaultParmValue: {
        uint16_t skip = read_u16(f);
        if (!skipped_optional_) {
            f.ip += skip;
        } else {
            while (f.ip < f.code_size && f.code[f.ip] != EX_EndParmValue) step(f, ctx, result);
            ++f.ip;
        }
        skipped_optional_ = false;
        return;
    }
    case EX_EmptyParmValue:
        skipped_optional_ = true;
        return;
    case EX_Assert:
    case EX_GotoLabel:
    case EX_New:
        step_cold(f, ctx, t, result); return;
    case EX_LabelTable:
        fail(&f, "executed into a label table");
    case EX_DynArrayInsert:
    case EX_DynArrayRemove:
    case EX_DynArrayAdd:
    case EX_DynArrayAddItem:
    case EX_DynArrayRemoveItem:
    case EX_DynArrayInsertItem:
    case EX_DynArrayFind:
    case EX_DynArrayFindStruct:
        dyn_array_op(f, ctx, t, result);
        return;
    case EX_IteratorNext:
    case EX_IteratorPop:
        fail(&f, "iterator token outside an iterator loop");
    case EX_DynArraySort:
    case EX_DebugInfo:
    case EX_JumpIfFilterEditorOnly:
    default:
        step_cold(f, ctx, t, result); return;
    }
}

// Assignment to the Length of a dynamic array.
void Vm::assign_length(Frame& f, Object* ctx) {
    ScriptArray* arr = length_target_;
    Property* inner = length_inner_;
    length_target_ = nullptr;
    int32_t n = 0;
    step(f, ctx, reinterpret_cast<uint8_t*>(&n));
    if (n < 0) n = 0;
    for (int32_t i = n; i < arr->num; ++i)
        prop_destroy_elem(inner, static_cast<uint8_t*>(arr->data) + i * inner->elem_size);
    int32_t old = arr->num;
    array_resize(*arr, n, inner->elem_size);
    if (inner->pk == PropKind::Struct && inner->ref)
        for (int32_t i = old; i < n; ++i) {
            auto* ss = static_cast<ScriptStruct*>(inner->ref);
            if (!ss->defaults.empty())
                struct_copy(ss, static_cast<uint8_t*>(arr->data) + i * inner->elem_size,
                            ss->defaults.data());
        }
}

// An element of the array that the last variable expression named.
void Vm::array_element(Frame& f, int32_t idx, uint8_t* result) {
    if (!prop || !prop_addr) {
        // A missing array lvalue still describes one element, not the array.
        prop = prop && prop->pk == PropKind::Array ? prop_inner(prop) : nullptr;
        return;  // None context already warned; UE3 writes nothing.
    }
    if (prop->pk != PropKind::Array || !prop->ref)
        fail(&f, "dynamic array element on a non-array");
    auto* arr = reinterpret_cast<ScriptArray*>(prop_addr);
    auto* inner = static_cast<Property*>(prop->ref);
    if (idx < 0 || idx >= arr->num) {
        if (result || idx < 0 || fixed_lists_) {
            warn(f, "accessed array '" + names().str(prop->name) + "' out of bounds");
            prop_addr = nullptr;
            prop = inner;
            if (result) zero_result(inner, 0, result);
            return;
        }
        int32_t old = arr->num;
        array_resize(*arr, idx + 1, inner->elem_size);
        if (inner->pk == PropKind::Struct && inner->ref) {
            auto* ss = static_cast<ScriptStruct*>(inner->ref);
            if (!ss->defaults.empty())
                for (int32_t i = old; i < idx; ++i)  // the PC (0x0114B38D) leaves the last one at zero
                    struct_copy(ss, static_cast<uint8_t*>(arr->data) + i * inner->elem_size,
                                ss->defaults.data());
        }
    }
    prop = inner;
    prop_addr = static_cast<uint8_t*>(arr->data) + idx * inner->elem_size;
    if (result) prop_copy_elem(inner, result, prop_addr);
}

// PRE_ITERATOR / POST_ITERATOR: `advance` fills the loop variables and
// returns false when the iteration is over.
void Vm::none_context(Frame& f, uint8_t* result, int32_t receiver_ip) {
    warn(f, std::string("Accessed None") + (prop ? " '" + names().str(prop->name) + "'" : ""));
    const uint8_t* code = f.script();
    read_u16(f);  // stored skip: not reliable in this game's bytecode, see below
    const bool pc = pc_script(f.node);
    Object* field = pc ? nullptr : obj_at(f);
    const uint8_t kind = pc ? 0 : code[f.ip++];
    const uint16_t result_size = pc ? read_u16(f) : 0;
    if (pc && f.ip + 5 <= f.code_size) {
        // v536 stores a PC byte count, not a reflected field. Prefer the
        // actual host type for object pointers and owning return values.
        const auto tok = code[f.ip];
        if (tok == EX_InstanceVariable || tok == EX_DefaultVariable || tok == EX_FinalFunction)
            field = lk_.object(mem_u32(code + f.ip + 1));
        // A virtual call carries a name. With a direct object variable the
        // declared receiver class still supplies its signature when None.
        // Nested expressions may leave prop pointing at an unrelated value.
        if (tok == EX_VirtualFunction && f.ip + 9 <= f.code_size && prop &&
            prop->pk == PropKind::Object && prop->ref && prop->ref->kind == ObjKind::Class) {
            const auto receiver = code[receiver_ip];
            if (receiver == EX_LocalVariable || receiver == EX_InstanceVariable ||
                receiver == EX_DefaultVariable || receiver == EX_LocalOutVariable)
                field = lk_.find_function(static_cast<Class*>(prop->ref), mem_name(code + f.ip + 1));
        }
    }
    // The compiler's skip disagrees with the sub-expression size in 421 of
    // 22,174 contexts of the game (docs/KNOWN_DIVERGENCES.md), so skip the
    // exact expression by parsing it.
    int32_t end = script_expr_end(f.script(), f.code_size, f.ip, f.node);
    if (end < 0) fail(&f, "cannot skip the expression of a None context");
    f.ip = end;
    prop_addr = nullptr;
    const bool property_field = field && field->kind == ObjKind::Property;
    // A skipped lvalue still has a type. EX_Let needs it to destroy owning
    // values (e.g. ScriptArray-backed strings) evaluated into its discard temp.
    prop = !result && property_field ? static_cast<Property*>(field) : nullptr;
    prop_object = nullptr;
    if (result) {
        if (property_field) zero_result(static_cast<Property*>(field), 0, result);
        else if (field && field->kind == ObjKind::Function && static_cast<Function*>(field)->return_prop)
            zero_result(static_cast<Function*>(field)->return_prop, 0, result);
        else if (!pc) zero_result(nullptr, kind, result);
        else if (result_size == 1 || result_size == 4 || result_size == 8)
            std::memset(result, 0, result_size);
        else if (result_size) fail(&f, "untyped PC context result");
    }
}

uint8_t* Vm::unlinked_instance_operand(Frame& f, Object* ctx, const Property* p) {
    if (p->pk == PropKind::Class && names().str(p->name) == "Class" &&
        p->outer && p->outer->path() == "Core.Object")
        return reinterpret_cast<uint8_t*>(&ctx->cls);
    if (p->pk == PropKind::Name && names().str(p->name) == "Name" &&
        p->outer && p->outer->path() == "Core.Object")
        return reinterpret_cast<uint8_t*>(&ctx->name);
    if (!ctx->props) fail(&f, "instance variable on an object without storage");
    return checked_prop_addr(ctx, p);
}

void Vm::missing_assignment(Frame& f, Object* ctx) {
    Property* p = prop;
    warn(f, "assignment through None");
    Temp discarded(p, std::max(1024, p ? p->size() : 0));
    step(f, ctx, discarded.data());
}

void Vm::copy_struct_member(Frame& f, Object* ctx, uint8_t* result,
                            const Struct* type, Property* member) {
    SmallBuf buffer(type->props_size);
    prop_addr = nullptr;
    {
        MemberBase base(*this, f.code[f.ip]);
        step(f, ctx, buffer.data);
    }
    prop = member;
    if (result) prop_copy(member, result, buffer.data + member->offset);
    struct_destroy(type, buffer.data);
    prop_addr = nullptr;
}

void Vm::missing_indexed_native(Frame& f, Object* self, int index, uint8_t* result) {
    auto it = lk_.natives_by_index().find(index);
    if (it == lk_.natives_by_index().end()) {
        missing_.insert(std::to_string(index));
        fail(&f, "native not implemented: " + std::to_string(index));  // nobody knows its arguments
    }
    missing_native(&f, it->second);
    answer_nothing(f, self, it->second, result);
}

void Vm::missing_native(const Frame* f, const Function* fn) {
    missing_.insert(fn->path());
    if (strict_) fail(f, "native not implemented: " + fn->path());
    if (absent_at_ != now) {
        absent_at_ = now;
        absent_calls_ = 0;
    }
    if (++absent_calls_ <= kAbsentCalls) return;
    absent_calls_ = 0;
    fail(f, "the script waits for " + fn->path());
}

// Takes the arguments of the call, so that the script goes on behind them. An out parameter keeps
// its value and the result is zero.
void Vm::answer_nothing(Frame& f, Object* self, const Function* fn, uint8_t* result) {
    if (!f.parm_buffer) {
        for (Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            if (f.ip >= f.code_size || f.code[f.ip] == EX_EndFunctionParms) break;
            Temp unused(p, p->size());
            step(f, f.object, unused.data());
        }
        finish(f);
    }
    if (result && fn->return_prop) zero_result(fn->return_prop, 0, result);
    // State code goes on at the next tick: a loop that waits there must not hold this one.
    if (&f == state_frame_ && self) state_of(self).latent = [](float) { return true; };
}

void Vm::missing_virtual(Frame& f, Object* self, Name name) {
    fail(&f, "function " + names().str(name) + " not found on " + (self ? self->path() : "None"));
}

void Vm::synthesized_operand(Frame& f, const Object* o) {
    fail(&f, "native-only property " + o->path() + " is not implemented");
}

int32_t Vm::iterator_exit(Frame& f) {
    const uint16_t end = read_u16(f);
    if (end < f.ip || end >= f.code_size || f.code[end] != EX_IteratorPop)
        fail(&f, "invalid iterator end");
    return int32_t(end) + 1;
}

void Vm::step_cold(Frame& f, Object* ctx, uint8_t t, uint8_t* result) {
    switch (t) {
    case EX_DefaultVariable: {
        Property* p = prop_at(f);
        Object* d = nullptr;
        if (ctx && (ctx->flags & RF_ClassDefaultObject)) d = ctx;
        else if (ctx && ctx->archetype && ctx->archetype->props) d = ctx->archetype;
        else if (ctx && ctx->cls) d = ctx->cls->cdo;
        if (!d || !d->props) fail(&f, "default variable without defaults");
        prop = p;
        prop_addr = checked_prop_addr(d, p);
        prop_object = nullptr;
        if (!result) lend(d, p);  // the assignment does not know this owner
        if (result) {
            if (prop_addr) copy_var(p, result, prop_addr);
            else zero_result(p, 0, result);
        }
        return;
    }
    case EX_NativeParm: {
        // Body of a native function when it is run from a parameter buffer.
        Property* p = prop_at(f);
        if (result) {
            prop_object = nullptr;
            prop = p;
            if (p->prop_flags & CPF_OutParm) {
                OutParm* o = f.out_parms;
                while (o && o->prop != p) o = o->next;
                prop_addr = o ? o->addr : f.locals + p->offset;
            } else {
                prop_addr = f.locals + p->offset;
                prop_copy(p, result, prop_addr);
            }
        }
        return;
    }
    case EX_EmptyDelegate:
        if (result) { ScriptDelegate d; std::memcpy(result, &d, sizeof d); }
        return;
    case EX_RotationConst: {
        Rot3 r{mem_i32(f.code + f.ip), mem_i32(f.code + f.ip + 4), mem_i32(f.code + f.ip + 8)};
        f.ip += 12;
        if (result) put_rot(result, r);
        return;
    }
    case EX_VectorConst: {
        Vec3 v{mem_f32(f.code + f.ip), mem_f32(f.code + f.ip + 4), mem_f32(f.code + f.ip + 8)};
        f.ip += 12;
        if (result) put_vec(result, v);
        return;
    }
    case EX_InterfaceContext: {
        ScriptInterface si;
        step(f, ctx, reinterpret_cast<uint8_t*>(&si));
        if (result) put_object(result, si.object);
        return;
    }
    case EX_ArrayElement: {
        int32_t idx = 0;
        step(f, ctx, reinterpret_cast<uint8_t*>(&idx));
        prop = nullptr;
        prop_addr = nullptr;
        step(f, ctx, nullptr);
        if (prop && prop_addr) {
            if (idx < 0 || idx >= prop->array_dim) {
                warn(f, "static array index out of bounds");
                idx = std::clamp(idx, 0, prop->array_dim - 1);
            }
            prop_addr += idx * prop->elem_size;
            if (result) prop_copy_elem(prop, result, prop_addr);
        }
        // No variable (None context already warned): UE3 writes nothing.
        return;
    }
    case EX_DynArrayElement: {
        int32_t idx = 0;
        step(f, ctx, reinterpret_cast<uint8_t*>(&idx));
        prop = nullptr;
        prop_addr = nullptr;
        step(f, ctx, nullptr);
        array_element(f, idx, result);
        return;
    }
    case EX_InterfaceCast: {
        obj_at(f);
        Object* o = nullptr;
        step(f, ctx, reinterpret_cast<uint8_t*>(&o));
        if (result) {
            ScriptInterface si;
            si.object = o;
            std::memcpy(result, &si, sizeof si);
        }
        return;
    }
    case EX_DelegateFunction: {
        uint8_t local = f.code[f.ip++];
        Property* dp = prop_at(f);
        Name fallback = name_at(f);
        uint8_t* addr = local ? f.locals + dp->offset : (ctx && ctx->props ? ctx->props + dp->offset : nullptr);
        ScriptDelegate d;
        if (addr) std::memcpy(&d, addr, sizeof d);
        Object* target = d.object ? d.object : ctx;
        Name fname = d.function.none() ? fallback : d.function;
        Function* fn = find_function(target, fname);
        if (!fn) fail(&f, "delegate target " + names().str(fname) + " not found");
        call_function(f, target, fn, result);
        return;
    }
    case EX_DelegateProperty: {
        Name fname = name_at(f);
        if (!pc_script(f.node)) obj_at(f);
        if (result) {
            ScriptDelegate d;
            d.object = fname.none() ? nullptr : ctx;
            d.function = fname;
            std::memcpy(result, &d, sizeof d);
        }
        return;
    }
    case EX_InstanceDelegate: {
        Name fname = name_at(f);
        if (result) {
            ScriptDelegate d;
            d.object = ctx;
            d.function = fname;
            std::memcpy(result, &d, sizeof d);
        }
        return;
    }
    case EX_EqualEqual_DelDel:
    case EX_NotEqual_DelDel:
    case EX_EqualEqual_DelFunc:
    case EX_NotEqual_DelFunc: {
        ScriptDelegate a, b;
        step(f, ctx, reinterpret_cast<uint8_t*>(&a));
        step(f, ctx, reinterpret_cast<uint8_t*>(&b));
        finish(f);
        Object* ao = a.object ? a.object : ctx;
        Object* bo = b.object ? b.object : ctx;
        bool eq = a.function == b.function && (a.function.none() || ao == bo);
        if (t == EX_EqualEqual_DelFunc || t == EX_NotEqual_DelFunc) eq = a.function == b.function;
        bool r = (t == EX_EqualEqual_DelDel || t == EX_EqualEqual_DelFunc) ? eq : !eq;
        if (result) put_bool(result, r);
        return;
    }
    case EX_Iterator: {
        const int32_t end_operand = script_expr_end(f.script(), f.code_size, f.ip, f.node);
        if (end_operand < 0) fail(&f, "invalid iterator expression");
        step(f, ctx, result);
        // The native consumes the loop end and runs the body. A None context
        // skips the native call and leaves us at the serialized end operand.
        if (f.ip == end_operand) f.ip = iterator_exit(f);
        return;
    }
    case EX_DynArrayIterator: {
        const int32_t at = f.ip - 1;
        prop = nullptr;
        prop_addr = nullptr;
        step(f, ctx, nullptr);
        Property* ap = prop;
        auto* arr = reinterpret_cast<ScriptArray*>(prop_addr);
        if (!ap || ap->pk != PropKind::Array || !arr) {
            const int32_t header_end = script_expr_end(f.script(), f.code_size, at, f.node);
            if (header_end < 0) fail(&f, "invalid array iterator expression");
            f.ip = header_end - 2;  // the iterator header ends with its loop offset
            f.ip = iterator_exit(f);
            return;
        }
        auto* inner = static_cast<Property*>(ap->ref);
        prop = nullptr;
        prop_addr = nullptr;
        prop_object = nullptr;
        step(f, ctx, nullptr);
        uint8_t* item = prop_addr;
        if (item) lend(prop_object, prop);
        ++f.ip;  // index present flag (the expression is always serialized)
        prop = nullptr;
        prop_addr = nullptr;
        step(f, ctx, nullptr);
        Property* index_prop = prop;
        uint8_t* index_addr = prop_addr;
        const bool skip_null = inner->pk == PropKind::Object || inner->pk == PropKind::Class ||
                               inner->pk == PropKind::Component;
        int32_t i = 0;
        iterate(f, [&]() -> bool {
            if (skip_null) {
                Object* o = nullptr;
                while (!o && i < arr->num) {
                    std::memcpy(&o, static_cast<uint8_t*>(arr->data) + i * inner->elem_size, sizeof o);
                    if (item) std::memcpy(item, &o, sizeof o);
                    if (index_prop && index_addr) put_int(index_addr, i);
                    ++i;
                }
                return o != nullptr;
            }
            if (i >= arr->num) return false;
            if (item) prop_copy_elem(inner, item, static_cast<uint8_t*>(arr->data) + i * inner->elem_size);
            if (index_prop && index_addr) put_int(index_addr, i);
            ++i;
            return true;
        });
        return;
    }
    case EX_ReturnNothing: {
        Property* p = prop_at(f);
        zero_result(p, 0, result);
        return;
    }
    case EX_EatReturnValue: {
        Property* p = prop_at(f);
        Temp tmp(p, p->size());
        step(f, ctx, tmp.data());
        return;
    }
    case EX_StringConst: {
        const char* s = reinterpret_cast<const char*>(f.code + f.ip);
        size_t n = 0;  // bounded strlen (newlib hides strnlen in strict C++17)
        while (n < size_t(f.code_size - f.ip) && s[n]) ++n;
        f.ip += int32_t(n + 1);
        if (result) put_str(result, std::string(s, n));
        return;
    }
    case EX_UnicodeStringConst: {
        std::string s;
        for (;;) {
            uint16_t c = read_u16(f);
            if (!c) break;
            s.push_back(c < 0x100 ? char(c) : '?');
        }
        if (result) put_str(result, s);
        return;
    }
    case EX_Switch: {
        const bool pc = pc_script(f.node);
        Object* field = pc ? nullptr : obj_at(f);
        uint8_t kind = pc ? 0 : f.code[f.ip++];
        Property* sp = field && field->kind == ObjKind::Property ? static_cast<Property*>(field) : nullptr;
        if (field && field->kind == ObjKind::Function) sp = static_cast<Function*>(field)->return_prop;
        int32_t size = sp ? sp->elem_size : 0;
        if (pc) {
            size = read_u16(f);
            // TdAIController.SetMeleeType uses size zero for string cases.
            if (!size) kind = 13;
        } else if (!sp) {
            switch (kind) {
            case 1: size = 1; break;
            case 2: case 3: case 4: size = 4; break;
            case 5: size = P; break;
            case 6: size = 8; break;
            case 13: size = int32_t(sizeof(ScriptArray)); break;
            default: size = 4; break;
            }
        }
        if (field && field->kind == ObjKind::Enum) size = 1;
        const bool is_str = (sp && sp->pk == PropKind::Str) || (!sp && kind == 13);
        uint8_t sw[256] = {}, cv[256] = {};
        if (size > 256) fail(&f, "switch value too large");
        step(f, ctx, sw);
        for (;;) {
            if (f.ip >= f.code_size || f.code[f.ip] != EX_Case) fail(&f, "switch without case");
            ++f.ip;
            uint16_t next = read_u16(f);
            if (next == kNoSkip) break;
            step(f, ctx, cv);
            bool eq = is_str ? str_get(*reinterpret_cast<ScriptArray*>(sw)) ==
                                   str_get(*reinterpret_cast<ScriptArray*>(cv))
                             : std::memcmp(sw, cv, size_t(size)) == 0;
            if (is_str) array_free(*reinterpret_cast<ScriptArray*>(cv));
            if (eq) break;
            f.ip = next;
        }
        if (is_str) array_free(*reinterpret_cast<ScriptArray*>(sw));
        return;
    }
    case EX_Case: {
        // Reached by falling through from the previous case body: skip it.
        uint16_t next = read_u16(f);
        if (next != kNoSkip) {
            // Evaluate and discard the case label so the stream stays in sync.
            Temp scratch(nullptr, 256);
            step(f, ctx, scratch.data());
        }
        return;
    }
    case EX_StructCmpEq:
    case EX_StructCmpNe: {
        Object* st = obj_at(f);
        if (!st || st->kind != ObjKind::ScriptStruct) fail(&f, "struct compare on a non-struct");
        auto* ss = static_cast<Struct*>(st);
        SmallBuf a(ss->props_size), b(ss->props_size);
        step(f, ctx, a.data);
        step(f, ctx, b.data);
        bool eq = struct_identical(ss, a.data, b.data);
        struct_destroy(ss, a.data);
        struct_destroy(ss, b.data);
        if (result) put_bool(result, t == EX_StructCmpEq ? eq : !eq);
        return;
    }
    case EX_New: {
        Object* outer = nullptr;
        // The cooked name operand is a string expression, not a Name.
        // Evaluate it into owned FString storage before interning the name.
        StrTemp instance_name;
        uint32_t flags = 0;
        Object* cls = nullptr;
        step(f, ctx, reinterpret_cast<uint8_t*>(&outer));
        step(f, ctx, instance_name.data());
        step(f, ctx, reinterpret_cast<uint8_t*>(&flags));
        step(f, ctx, reinterpret_cast<uint8_t*>(&cls));
        Object* archetype = nullptr;
        if (pc_script(f.node))
            step(f, ctx, reinterpret_cast<uint8_t*>(&archetype));
        if (!cls || cls->kind != ObjKind::Class) fail(&f, "new with a non-class");
        Object* o = new_object(static_cast<Class*>(cls), outer,
                               names().make_split(str_get(instance_name.a)));
        // UE3's new with an explicit template initializes the object from the
        // template's property values instead of the class defaults (the
        // pickup-mesh copy in TdPickup.SetPickupMesh relies on it).
        if (archetype && archetype->props && archetype->is_a(static_cast<Class*>(cls))) {
            for (Property* prop : static_cast<Class*>(cls)->all_props) {
                // prop_destroy clears the whole word of a flag, and with it the flags that share the word.
                if (prop_requires_destroy(prop)) prop_destroy(prop, o->props + prop->offset);
                prop_copy(prop, o->props + prop->offset, archetype->props + prop->offset);
            }
            o->archetype = archetype;
            note_lifetime(o);
        }
        // These cooked subobjects read the controller through reflected
        // Core.Object.Outer, not the native object header.
        if (!pc_script(f.node) && (o->is_a(lk_.find_class("Engine.CheatManager")) ||
                                  o->is_a(lk_.find_class("AliceGame.AlicePersistentDataManager"))))
            if (auto* property = o->cls->find_prop(names().make("Outer"));
                property && property->pk == PropKind::Object) {
                put_object(o->props + property->offset, outer);
                note_reference(o, outer);
            }
        if (result) put_object(result, o);
        return;
    }
    case EX_Assert: {
        uint16_t line = read_u16(f);
        ++f.ip;  // debug-only flag
        uint32_t v = 0;
        step(f, ctx, reinterpret_cast<uint8_t*>(&v));
        if (!v) warn(f, "assertion failed (line " + std::to_string(line) + ")");
        return;
    }
    case EX_GotoLabel: {
        Name label;
        step(f, ctx, reinterpret_cast<uint8_t*>(&label));
        if (!goto_label(ctx, label)) warn(f, "goto label " + names().str(label) + " not found");
        f.ip = f.code_size;  // process_state resumes at the new label
        return;
    }
    default: {
        char b[96];
        std::snprintf(b, sizeof b, "token 0x%02X (%s) is not implemented", t, tok_name(t));
        fail(&f, b);
    }
    }
}

void Vm::dyn_array_op(Frame& f, Object* ctx, uint8_t t, uint8_t* result) {
    prop = nullptr;
    prop_addr = nullptr;
    prop_object = nullptr;
    step(f, ctx, nullptr);
    Property* ap = prop;
    if (prop_addr && (t == EX_DynArrayAdd || t == EX_DynArrayInsert || t == EX_DynArrayAddItem ||
                      t == EX_DynArrayInsertItem)) lend(prop_object, ap);
    auto* arr = reinterpret_cast<ScriptArray*>(prop_addr);
    if (ap && ap->pk != PropKind::Array) fail(&f, "array operation on a non-array");
    Property* inner = ap ? static_cast<Property*>(ap->ref) : nullptr;
    const bool has_skip = t == EX_DynArrayAddItem || t == EX_DynArrayRemoveItem ||
                          t == EX_DynArrayInsertItem || t == EX_DynArrayFind ||
                          t == EX_DynArrayFindStruct;
    uint16_t skip = has_skip ? read_u16(f) : 0;
    const bool pc = pc_script(f.node);
    if (!arr) {
        if (has_skip) f.ip += skip;
        else if (pc) {
            for (int i = 0; i < (t == EX_DynArrayAdd ? 1 : 2); ++i) {
                const int end = script_expr_end(f.script(), f.code_size, f.ip, f.node);
                if (end < 0) fail(&f, "cannot skip PC array operand");
                f.ip = end;
            }
        } else {
            Temp scratch(nullptr, 64);
            while (f.ip < f.code_size && f.code[f.ip] != EX_EndFunctionParms) step(f, ctx, scratch.data());
            ++f.ip;
        }
        if (result) put_int(result, t == EX_DynArrayFind || t == EX_DynArrayFindStruct ? -1 : 0);
        return;
    }
    auto elem = [&](int32_t i) { return static_cast<uint8_t*>(arr->data) + i * inner->elem_size; };
    auto init_struct = [&](int32_t from, int32_t to) {
        if (inner->pk != PropKind::Struct || !inner->ref) return;
        auto* ss = static_cast<ScriptStruct*>(inner->ref);
        if (ss->defaults.empty()) return;
        for (int32_t i = from; i < to; ++i) struct_copy(ss, elem(i), ss->defaults.data());
    };
    auto insert_zeroed = [&](int32_t at, int32_t count) {
        int32_t old = arr->num;
        array_resize(*arr, old + count, inner->elem_size);
        std::memmove(elem(at + count), elem(at), size_t((old - at) * inner->elem_size));
        std::memset(elem(at), 0, size_t(count * inner->elem_size));
        init_struct(at, at + count);
    };
    auto remove = [&](int32_t at, int32_t count) {
        for (int32_t i = at; i < at + count; ++i) prop_destroy_elem(inner, elem(i));
        std::memmove(elem(at), elem(at + count), size_t((arr->num - at - count) * inner->elem_size));
        array_resize(*arr, arr->num - count, inner->elem_size);
    };
    switch (t) {
    case EX_DynArrayAdd: {
        int32_t count = 0;
        step(f, ctx, reinterpret_cast<uint8_t*>(&count));
        if (!pc) finish(f);
        int32_t at = arr->num;
        if (count > 0) insert_zeroed(at, count);
        if (result) put_int(result, at);
        return;
    }
    case EX_DynArrayInsert: {
        int32_t at = 0, count = 0;
        step(f, ctx, reinterpret_cast<uint8_t*>(&at));
        step(f, ctx, reinterpret_cast<uint8_t*>(&count));
        if (!pc) finish(f);
        if (count <= 0) return;
        at = std::clamp(at, 0, arr->num);
        insert_zeroed(at, count);
        return;
    }
    case EX_DynArrayRemove: {
        int32_t at = 0, count = 0;
        step(f, ctx, reinterpret_cast<uint8_t*>(&at));
        step(f, ctx, reinterpret_cast<uint8_t*>(&count));
        if (!pc) finish(f);
        if (count <= 0 || at < 0 || at + count > arr->num) {
            if (count > 0) warn(f, "array remove out of bounds");
            return;
        }
        remove(at, count);
        return;
    }
    case EX_DynArrayAddItem:
    case EX_DynArrayInsertItem: {
        int32_t at = arr->num;
        if (t == EX_DynArrayInsertItem) step(f, ctx, reinterpret_cast<uint8_t*>(&at));
        Temp item(inner, inner->elem_size);
        step(f, ctx, item.data());
        if (!pc) finish(f);
        at = std::clamp(at, 0, arr->num);
        insert_zeroed(at, 1);
        prop_copy_elem(inner, elem(at), item.data());
        if (result) put_int(result, at);
        return;
    }
    case EX_DynArrayRemoveItem: {
        Temp item(inner, inner->elem_size);
        step(f, ctx, item.data());
        if (!pc) finish(f);
        for (int32_t i = 0; i < arr->num;) {
            if (prop_identical_elem(inner, elem(i), item.data())) remove(i, 1);
            else ++i;
        }
        return;
    }
    case EX_DynArrayFind: {
        Temp item(inner, inner->elem_size);
        step(f, ctx, item.data());
        if (!pc) finish(f);
        int32_t found = -1;
        for (int32_t i = 0; i < arr->num; ++i)
            if (prop_identical_elem(inner, elem(i), item.data())) { found = i; break; }
        if (result) put_int(result, found);
        return;
    }
    case EX_DynArrayFindStruct: {
        Name member;
        step(f, ctx, reinterpret_cast<uint8_t*>(&member));
        if (inner->pk != PropKind::Struct || !inner->ref) fail(&f, "Find(member) on a non-struct array");
        Property* mp = static_cast<Struct*>(inner->ref)->find_prop(member);
        if (!mp) fail(&f, "Find: struct has no member " + names().str(member));
        Temp item(mp, mp->elem_size);
        step(f, ctx, item.data());
        if (!pc) finish(f);
        int32_t found = -1;
        for (int32_t i = 0; i < arr->num; ++i)
            if (prop_identical_elem(mp, elem(i) + mp->offset, item.data())) { found = i; break; }
        if (result) put_int(result, found);
        return;
    }
    default: fail(&f, "array operation not implemented");
    }
}

void Vm::primitive_cast(Frame& f, Object* ctx, uint8_t kind, uint8_t* result) {
    auto eval = [&](void* p) { step(f, ctx, static_cast<uint8_t*>(p)); };
    switch (kind) {
    case 0x39: {  // RotatorToVector
        Rot3 r{};
        eval(&r);
        float v[3];
        rot_to_vector(r.pitch, r.yaw, v);
        if (result) put_vec(result, Vec3{v[0], v[1], v[2]});
        return;
    }
    case 0x3B: { uint8_t b = 0; eval(&b); if (result) put_bool(result, b != 0); return; }
    case 0x3C: { uint8_t b = 0; eval(&b); if (result) put_float(result, b); return; }
    case 0x3D: { int32_t i = 0; eval(&i); if (result) put_byte(result, uint8_t(i)); return; }
    case 0x3E: { int32_t i = 0; eval(&i); if (result) put_bool(result, i != 0); return; }
    case 0x3F: { int32_t i = 0; eval(&i); if (result) put_float(result, float(i)); return; }
    case 0x40: { uint32_t b = 0; eval(&b); if (result) put_byte(result, uint8_t(b & 1)); return; }
    case 0x41: { uint32_t b = 0; eval(&b); if (result) put_int(result, int32_t(b & 1)); return; }
    case 0x42: { uint32_t b = 0; eval(&b); if (result) put_float(result, float(b & 1)); return; }
    case 0x43: { float x = 0; eval(&x); if (result) put_byte(result, uint8_t(ue_trunc(x))); return; }
    case 0x44: { float x = 0; eval(&x); if (result) put_int(result, ue_trunc(x)); return; }
    case 0x45: { float x = 0; eval(&x); if (result) put_bool(result, x != 0.f); return; }
    case 0x47: { Object* o = nullptr; eval(&o); if (result) put_bool(result, o != nullptr); return; }
    case 0x48: { Name n; eval(&n); if (result) put_bool(result, !n.none()); return; }
    case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x60: {
        StrTemp s;
        eval(s.data());
        std::string v = str_get(s.a);
        if (!result) return;
        if (kind == 0x49) put_byte(result, uint8_t(std::atoi(v.c_str())));
        else if (kind == 0x4A) put_int(result, std::atoi(v.c_str()));
        else if (kind == 0x4C) put_float(result, float(std::atof(v.c_str())));
        else if (kind == 0x60) put_name(result, names().make_split(v));  // 0x0114c7f0: "Label_0" is "Label", number 1
        else {
            std::string l = NameTable::lower(v);
            put_bool(result, l == "true" || l == "yes" || std::atoi(v.c_str()) != 0);
        }
        return;
    }
    case 0x4D:
    case 0x4E: {  // StringToVector / StringToRotator: "a,b,c"
        StrTemp st;
        eval(st.data());
        std::string v = str_get(st.a);
        double c[3] = {0, 0, 0};
        size_t pos = 0;
        for (int i = 0; i < 3; ++i) {
            c[i] = std::atof(v.c_str() + pos);
            size_t comma = v.find(',', pos);
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        if (!result) return;
        if (kind == 0x4D) put_vec(result, Vec3{float(c[0]), float(c[1]), float(c[2])});
        else put_rot(result, Rot3{int32_t(c[0]), int32_t(c[1]), int32_t(c[2])});
        return;
    }
    case 0x5A: {
        ScriptDelegate d;
        eval(&d);
        if (result) put_str(result, d.function.none() ? "None" : names().str(d.function));
        return;
    }
    case 0x4F: { Vec3 v{}; eval(&v); if (result) put_bool(result, v.x != 0 || v.y != 0 || v.z != 0); return; }
    case 0x50: {  // VectorToRotator
        Vec3 v{};
        eval(&v);
        float in[3] = {v.x, v.y, v.z};
        int32_t r[3];
        vector_to_rot(in, r);
        if (result) put_rot(result, Rot3{r[0], r[1], r[2]});
        return;
    }
    case 0x51: { Rot3 r{}; eval(&r); if (result) put_bool(result, r.pitch || r.yaw || r.roll); return; }
    case 0x52: {
        uint8_t b = 0;
        prop = nullptr;
        eval(&b);
        std::string s = std::to_string(b);
        if (prop && prop->pk == PropKind::Byte && prop->ref && prop->ref->kind == ObjKind::Enum) {
            auto* en = static_cast<Enum*>(prop->ref);
            if (b < en->values.size()) s = names().str(en->values[b]);
        }
        if (result) put_str(result, s);
        return;
    }
    case 0x53: { int32_t i = 0; eval(&i); if (result) put_str(result, std::to_string(i)); return; }
    case 0x54: { uint32_t b = 0; eval(&b); if (result) put_str(result, b ? "True" : "False"); return; }
    case 0x55: { float x = 0; eval(&x); if (result) put_str(result, fmt_float(x)); return; }
    case 0x56: { Object* o = nullptr; eval(&o); if (result) put_str(result, o ? names().str(o->name) : "None"); return; }
    case 0x57: { Name n; eval(&n); if (result) put_str(result, names().str(n)); return; }
    case 0x58: {
        Vec3 v{};
        eval(&v);
        if (result) put_str(result, fmt_float(v.x, 2) + "," + fmt_float(v.y, 2) + "," + fmt_float(v.z, 2));
        return;
    }
    case 0x59: {
        Rot3 r{};
        eval(&r);
        if (result)
            put_str(result, std::to_string(r.pitch) + "," + std::to_string(r.yaw) + "," + std::to_string(r.roll));
        return;
    }
    case 0x36: { ScriptInterface si; eval(&si); if (result) put_object(result, si.object); return; }
    case 0x38: { ScriptInterface si; eval(&si); if (result) put_bool(result, si.object != nullptr); return; }
    case 0x46: {
        obj_at(f);
        Object* o = nullptr;
        eval(&o);
        if (result) { ScriptInterface si; si.object = o; std::memcpy(result, &si, sizeof si); }
        return;
    }
    default: {
        char b[64];
        std::snprintf(b, sizeof b, "primitive cast 0x%02X is not implemented", kind);
        fail(&f, b);
    }
    }
}


ObjectSet Vm::unload_candidates(ObjectSet removed) const {
    // Runtime subobjects inherit the lifetime of their outer, transitively.
    const Class* actor = lk_.find_class("Engine.Actor");
    auto grow = [&](const auto& objects) {
        size_t before;
        do {
            before = removed.size();
            for (const auto& o : objects)
                if (removed.count(o->outer) || (o->is_a(actor) && removed.count(o->archetype)))
                    removed.insert(&*o);
        } while (removed.size() != before);
    };
    // Only marked objects can leave with a tracked level.
    if (!removed.empty() && lk_.uses_index() && ((*removed.begin())->lifetime & kMayLeave)) {
        grow(may_leave_);
        if (lk_.collector() != Collector::Check) return removed;
        const size_t indexed = removed.size();
        grow(created_);
        if (removed.size() != indexed) lk_.report_missed(*removed.begin(), "lifetime near");
        return removed;
    }
    grow(created_);
    return removed;
}

uint32_t Vm::add_unload_listener(UnloadListener listener) {
    const uint32_t id = next_unload_listener_++;
    unload_listeners_.emplace_back(id, std::move(listener));
    return id;
}

void Vm::remove_unload_listener(uint32_t id) {
    unload_listeners_.erase(std::remove_if(unload_listeners_.begin(), unload_listeners_.end(),
        [&](const auto& entry) { return entry.first == id; }), unload_listeners_.end());
}

void Vm::invalidate_unload_caches() {
    // The legacy MoveToward poll captures raw pawn/goal pointers. Unlike ME
    // path polls (501/503) it cannot re-read them from cleaned properties.
    // FinishAnim has the same fallback on classes without LatentSeqNode.
    for (auto& entry : states_) {
        auto& frame = entry.second;
        if (!frame.latent) continue;
        const auto* cls = entry.first->cls;
        if (!frame.latent_id || (frame.latent_id == 385 &&
            (!cls || !cls->find_prop(names().make("LatentSeqNode")))))
            frame.clear_latent();
    }
    for (auto& entry : function_cache_) entry = {};
    for (auto& entry : virtual_cache_) entry = {};
    for (auto& entry : tick_cache_) entry = {};
    length_target_ = nullptr;
    length_inner_ = nullptr;
}

void Vm::visit_latent_owners(const std::function<void(Object*)>& visit) const {
    for (const auto& entry : states_) if (entry.second.latent) visit(entry.first);
}

void Vm::visit_latent_objects(const Object* o, const std::function<void(Object*)>& visit) const {
    for (const auto* frame = o->state; frame; frame = frame->next_owner)
        if (frame->latent)
            for (auto* held : frame->latent_objects) if (held) visit(held);
}

void Vm::free_objects(const ObjectSet& removed) {
    for (const auto& entry : unload_listeners_) entry.second(removed);
    for (Object* o : removed) {
        if (o->state) forget_state(o);
        o->lifetime |= kLeft;
    }
    prop_addr = nullptr; prop = nullptr; prop_object = nullptr;
    length_target_ = nullptr;
    length_inner_ = nullptr;
    const auto left = [](const auto& o) { return (o->lifetime & kLeft) != 0; };
    lk_.forget_holders();
    may_leave_.erase(std::remove_if(may_leave_.begin(), may_leave_.end(), left), may_leave_.end());
    // The creation order stays. The memory goes like that of a level.
    created_.erase(std::remove_if(created_.begin(), created_.end(), [&](auto& o) {
        if (!left(o)) return false;
        lk_.retire(o.release());
        return true;
    }), created_.end());
    lk_.purge_departed();
}

ObjectSet Vm::unload_objects(ObjectSet exports) {
    auto removed = unload_candidates(std::move(exports));
    for (const auto& entry : unload_listeners_) entry.second(removed);
    prop_addr = nullptr; prop = nullptr; prop_object = nullptr;
    size_t slots = 0;
    bool indexed = !removed.empty() && lk_.uses_index();
    for (Object* o : removed) {
        if (o->state) forget_state(o);
        indexed = indexed && (o->lifetime & kMayLeave);
        slots += o->id != 0;
    }
    if (!indexed) {
        forget_decoded();
        removed = unload_unmarked(std::move(removed));
    }
    else {
        size_t created = 0;
        for (Object* o : removed) {
            o->lifetime |= kLeft;
            created += !o->id;
        }
        lk_.clear_holders(true);
        if (created) {
            const auto left = [&](const Object* o) { return removed.count(o) != 0; };
            may_leave_.erase(std::remove_if(may_leave_.begin(), may_leave_.end(), left), may_leave_.end());
            // The creation order stays. The memory goes with the linker's own.
            created_.erase(std::remove_if(created_.begin(), created_.end(), [&](auto& o) {
                if (!left(o.get())) return false;
                lk_.retire(o.release());
                return true;
            }), created_.end());
        }
        lk_.indexed_drop_ = true;
        lk_.dropped_slots_ = slots;
        if (lk_.collector() == Collector::Check) {
            const ObjectSet& all = removed;
            ReferenceCleaner cleaner;
            for (auto& o : created_) {
                if (cleaner.clear(o->cls, o->props, all)) lk_.report_missed(o.get(), "property");
                if (removed.count(o->archetype)) lk_.report_missed(o.get(), "archetype");
            }
            lk_.require_exact();
        }
    }
    return removed;
}

// The walk over every created object, for removals nobody tracked.
ObjectSet Vm::unload_unmarked(ObjectSet removed) {
    if (lk_.uses_index()) {
        const auto complete = [&] {
            const Class* actor = lk_.find_class("Engine.Actor");
            size_t before = removed.size();
            for (const auto& o : created_)
                if (removed.count(o->outer) || (o->is_a(actor) && removed.count(o->archetype))) removed.insert(o.get());
            return removed.size() == before;
        };
        while (!complete()) {}
    }
    const ObjectSet& dead = removed;
    ReferenceCleaner cleaner;
    if (lk_.tracks_departures()) {
        for (auto& o : created_) if (dead.count(o.get())) o->lifetime |= kLeft;
        lk_.forget_holders();
        may_leave_.erase(std::remove_if(may_leave_.begin(), may_leave_.end(),
            [](const Object* o) { return (o->lifetime & kLeft) != 0; }), may_leave_.end());
    }
    for (auto& o : created_) {
        if (removed.count(o.get())) {
            if (o->props) { struct_destroy(o->cls, o->props); std::free(o->props); o->props = nullptr; o->props_size = 0; }
        } else {
            cleaner.clear(o->cls, o->props, dead);
            if (removed.count(o->archetype)) o->archetype = nullptr;
        }
    }
    created_.erase(std::remove_if(created_.begin(), created_.end(),
        [&](const auto& o) { return removed.count(o.get()); }), created_.end());
    return removed;
}

}  // namespace amr
