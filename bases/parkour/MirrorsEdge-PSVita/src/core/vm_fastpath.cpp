#include "vm.h"

#include "natives_engine.h"
#include "perf.h"

#include <algorithm>

namespace amr {
namespace {

template <typename T>
T read_val(const uint8_t* addr) {
    T value;
    std::memcpy(&value, addr, sizeof value);
    return value;
}

enum Body : uint8_t {
    Angle = 1, StepInfo, ValidRange, InSight, CanSee, InitAPC,
    WalkingOrStanding, MeleeMove, IgnoreButton, IgnoreMove, IgnoreLook
};

struct BodySpec {
    const char* path;
    uint64_t fingerprint;
    // Bytecode addresses of property operands, including the leading opcode.
    std::array<int, 12> operands;
};

// These offsets are in the VM's memory-layout bytecode. The fingerprint covers
// the jumps and constants as well as the resolved paths and virtual names.
constexpr BodySpec specs[] = {
    {"AliceGame.AlicePlayerController.CalcAngleBetweenVectors", 0x214109090ec0b7cb,
     {181, 41, 99, 120, 236, -1}},
    {"AliceGame.TargetingMode_BreakableActor.GetCurrentStepInfo", 0xe8bc116d3f042594,
     {74, 95, 55, 205, 263, 320, 377, 434, 234, 291, 348, 405}},
    {"AliceGame.TargetingMode_BreakableActor.IsInValidRange", 0x06c54edd0cee3d0e,
     {1, 50, 92, 143, 202, 257, 390, 20, 297, -1}},
    {"AliceGame.AlicePlayerCamera.InSight", 0x4e4faa759cce2e40,
     {10, 119, 182, -1}},
    {"AliceGame.AlicePlayerCamera.CanSeeEx", 0xa4cd627d431097d0,
     {16, 73, -1}},
    {"AliceGame.MorphSkeletalMeshActor.InitAPC", 0x81a5116e5fd69b89,
     {4, -1}},
    {"TdGame.TdBotPawn.WalkingOrStanding", 0x1688f75dcc77774c, {9, 23, 33, 39, 58, 75, 92, -1}},
    {"TdGame.TdBotPawn.IsInMeleeMove", 0x6a770436a2b20df8, {6, 22, 39, -1}},
    {"TdGame.TdPlayerController.IsButtonInputIgnored", 0x570cc43a3cea645d, {4, -1}},
    {"Engine.PlayerController.IsMoveInputIgnored", 0xaeaf628cbcbc5967, {4, -1}},
    {"Engine.PlayerController.IsLookInputIgnored", 0xcb085b90d9b423ff, {4, -1}},
};
static_assert(std::size(specs) + 1 == VmFastPathStats::body_count);

// Indexed calls encode only the number. Verify the cooked Core mapping too:
// a different Core package could assign that slot to a different operator.
bool predicate_operator(int index, const Function* fn) {
    if (!fn) return false;
    switch (index) {
    case 130: return fn->name == names().make("AndAnd_BoolBool");
    case 132: return fn->name == names().make("OrOr_BoolBool");
    case 151: return fn->name == names().make("Greater_IntInt");
    case 154: return fn->name == names().make("EqualEqual_IntInt");
    case 174: return fn->name == names().make("Add_FloatFloat");
    case 178: return fn->name == names().make("LessEqual_FloatFloat");
    default: return false;
    }
}

uint64_t script_fingerprint(const Linker& lk, const Function& fn) {
    uint64_t hash = 14695981039346656037ull;
    const auto mix = [&](uint8_t b) { hash = (hash ^ b) * 1099511628211ull; };
    const auto text = [&](std::string_view str) {
        for (char c : str) mix(uint8_t(c));
        mix(0);
    };
    size_t cursor = 0;
    const auto literal_bytes_before = [&](size_t at) {
        while (cursor < at) mix(fn.script[cursor++]);
    };
    ScriptVisitor visitor;
    visitor.on_object_ref = [&](int32_t at, uint32_t id) {
        literal_bytes_before(at);
        const auto* object = lk.object(id);
        text(object ? object->path() : "None");
        cursor += script_ptr_size(&fn);
    };
    const auto name_operand = [&](int32_t at, Name name) {
        literal_bytes_before(at);
        text(names().str(name));
        cursor += 8;
    };
    visitor.on_virtual_call = name_operand;
    visitor.on_token = [&](int32_t at, uint8_t token) {
        if (token == EX_NameConst && size_t(at + 9) <= fn.script.size())
            name_operand(at + 1, mem_name(fn.script.data() + at + 1));
    };
    if (!walk_script(fn, visitor, nullptr)) return 0;
    literal_bytes_before(fn.script.size());
    return hash;
}

// Compare logical property storage, including every element of static and
// dynamic arrays, and compare floating-point values by their stored bits.
bool same_element(const Property* p, const uint8_t* a, const uint8_t* b);

bool same_property(const Property* p, const uint8_t* a, const uint8_t* b) {
    for (int32_t i = 0; i < p->array_dim; ++i) {
        const auto offset = i * p->elem_size;
        if (!same_element(p, a + offset, b + offset)) return false;
    }
    return true;
}

bool same_element(const Property* p, const uint8_t* a, const uint8_t* b) {
    if (p->pk == PropKind::Struct) {
        const auto* type = prop_struct_type(p);
        if (!type) return false;
        for (auto* field : type->all_props)
            if (!same_property(field, a + field->offset, b + field->offset)) return false;
        return true;
    }
    if (p->pk == PropKind::Array) {
        auto x = read_val<ScriptArray>(a);
        auto y = read_val<ScriptArray>(b);
        auto* inner = prop_inner(p);
        if (x.num != y.num || (!inner && x.num)) return false;
        for (int32_t i = 0; i < x.num; ++i) {
            const auto offset = i * inner->elem_size;
            if (!same_element(inner, static_cast<const uint8_t*>(x.data) + offset,
                              static_cast<const uint8_t*>(y.data) + offset)) return false;
        }
        return true;
    }
    return prop_identical_elem(p, a, b);
}

}  // namespace

bool parse_vm_fastpath(std::string_view value, VmFastPath& mode) {
    if (value == "0") mode = VmFastPath::Off;
    else if (value == "1") mode = VmFastPath::On;
    else if (value == "check") mode = VmFastPath::Check;
    else return false;
    return true;
}

void Vm::configure_fast_paths(VmFastPath mode) {
    fast_path_mode_ = VmFastPath::Off;
    me_fast_paths_pending_ = false;
    if (mode == VmFastPath::Off) return;
    const bool me = lk_.profile() == GameProfile::MirrorsEdge;
    fast_bodies_ = {};
    for (size_t i = 0; i < std::size(specs); ++i) {
        if (me != (i + 1 >= WalkingOrStanding)) continue;
        const auto& spec = specs[i];
        auto* fn = static_cast<Function*>(lk_.find(spec.path, "Function"));
        if (!fn || !(fn->func_flags & FUNC_Defined) ||
            (fn->func_flags & FUNC_Native) || script_fingerprint(lk_, *fn) != spec.fingerprint) continue;
        // ME bodies are pure, parameterless predicates with a single Bool return.
        if (me && (!fn->outer || fn->outer->kind != ObjKind::Class ||
                   fn->own_props.size() != 1 || !fn->return_prop || fn->own_props[0] != fn->return_prop ||
                   fn->props_size != 4 || fn->return_prop->offset != 0 ||
                   fn->return_prop->pk != PropKind::Bool || fn->return_prop->bool_mask != 1 ||
                   fn->return_prop->array_dim != 1 || fn->return_prop->elem_size != 4 ||
                   fn->return_prop->prop_flags != (CPF_Parm | CPF_OutParm | CPF_ReturnParm))) continue;
        bool safe = true;
        for (const auto* p : fn->own_props)
            if ((p->prop_flags & CPF_OutParm) && !(p->prop_flags & CPF_ReturnParm)) safe = false;
        ScriptVisitor calls;
        // An indexed native override can write through the VM, even if the
        // cooked operator was pure. Only accept the VM's registered Core bodies.
        calls.on_native = [&](int32_t at, int index) {
            const bool unused_trace_branch = i + 1 == CanSee && at >= 69;
            safe &= unused_trace_branch ||
                    (size_t(index) < core_native_indices_.size() && core_native_indices_.test(index));
            if (me && safe) safe = predicate_operator(index, native_fn_by_index_[size_t(index)]);
        };
        calls.on_function_ref = [&](int32_t at, uint32_t id) {
            auto* target = lk_.object(id);
            if (i + 1 == InitAPC && at == 17) return;  // iterator branch is interpreted
            safe &= (core_acos_ && target == core_acos_) ||
                    (target && target->kind == ObjKind::Function &&
                     native_of(static_cast<Function*>(target)) == alice_camera_project_native());
        };
        if (!walk_script(*fn, calls, nullptr) || !safe) continue;
        FastBody body;
        body.fn = fn;
        for (size_t j = 0; j < body.operands.size(); ++j) {
            int at = spec.operands[j];
            if (at < 0) break;
            auto* p = lk_.object(mem_u32(fn->script.data() + at + 1));
            if (!p || p->kind != ObjKind::Property || p->synthesized) {
                safe = false;
                break;
            }
            auto* field = static_cast<Property*>(p);
            if (me) {
                auto* cls = static_cast<Class*>(fn->outer);
                auto kind = PropKind::Byte;
                if (i + 1 == WalkingOrStanding) {
                    if (j == 1) kind = PropKind::Bool;
                    if (j == 2 || j == 3) kind = PropKind::Float;
                }
                const int size = kind == PropKind::Byte ? 1 : 4;
                if (field->pk != kind || field->header != HeaderProperty::None ||
                    field->array_dim != 1 || field->elem_size != size || field->offset < 0 ||
                    field->offset > cls->props_size - size || cls->find_prop(field->name) != field ||
                    (kind == PropKind::Bool && !field->bool_mask)) {
                    safe = false;
                    break;
                }
                body.required_bytes = std::max(body.required_bytes, field->offset + size);
            }
            body.operands[j] = field;
        }
        if (!safe) continue;
        fn->fast_body = uint8_t(i + 1);
        fast_bodies_[i + 1] = body;
        fast_path_mode_ = mode;
    }
}

bool Vm::eligible_fast_body(const FastBody& body, Frame& f) {
    switch (body.fn->fast_body) {
    case WalkingOrStanding:
    case MeleeMove:
    case IgnoreButton:
    case IgnoreMove:
    case IgnoreLook:
        // Profiling needs the original operator invocations and their timings.
        return f.ip == 0 && f.object && f.object->props && f.object->props_size >= body.required_bytes &&
               !perf::on && !perf::exclusive_on;
    case Angle:
    case StepInfo:
        return f.ip == 0;
    case InitAPC:
        return f.ip == 0 && f.object && f.object->props &&
               read_val<Object*>(f.object->props + body.operands[0]->offset);
    case InSight: {
        const auto* camera = body.fn->outer;
        // Project can write ClipX/ClipY on initialization. With the exact
        // camera class and positive dimensions it only reads object storage.
        return f.ip == 9 && f.object && f.object->cls == camera && f.object->props &&
               mem_f32(f.object->props + body.operands[1]->offset) > 0.f &&
               mem_f32(f.object->props + body.operands[2]->offset) > 0.f;
    }
    case CanSee: {
        if (f.ip != 14 || !f.object || f.object->cls != body.fn->outer || !f.object->props ||
            bool_get(body.operands[1], f.locals + body.operands[1]->offset)) return false;
        const auto& sight = fast_bodies_[InSight];
        return sight.fn && (!dispatch_state(f.object) || find_function(f.object, sight.fn->name) == sight.fn) &&
               mem_f32(f.object->props + sight.operands[1]->offset) > 0.f &&
               mem_f32(f.object->props + sight.operands[2]->offset) > 0.f;
    }
    case ValidRange: {
        const auto& angle = fast_bodies_[Angle];
        const auto& see = fast_bodies_[CanSee];
        const auto& sight = fast_bodies_[InSight];
        if (f.ip != 0 || !f.object || !f.object->props || !angle.fn || !see.fn || !sight.fn) return false;
        auto* controller = read_val<Object*>(f.object->props + body.operands[7]->offset);
        if (!controller || controller->cls != angle.fn->outer || !controller->props ||
            (dispatch_state(controller) && find_function(controller, angle.fn->name) != angle.fn))
            return false;
        auto* camera = read_val<Object*>(controller->props + body.operands[8]->offset);
        return camera && camera->cls == see.fn->outer && camera->props &&
               (!dispatch_state(camera) ||
                (find_function(camera, see.fn->name) == see.fn &&
                 find_function(camera, sight.fn->name) == sight.fn)) &&
               mem_f32(camera->props + sight.operands[1]->offset) > 0.f &&
               mem_f32(camera->props + sight.operands[2]->offset) > 0.f;
    }
    }
    return false;
}

void Vm::execute_fast_body(const FastBody& body, Frame& f, uint8_t* result) {
    // Input predicates read one byte and call nothing. Do not spill the
    // temporaries of the larger bodies on every input query (Thumb-2).
    if (body.fn->fast_body < IgnoreButton) return execute_call_body(body, f, result);
    skipped_optional_ = false;
    stats_.steps += 5;
    ++stats_.native_calls;
    prop = body.operands[0];
    prop_object = f.object;
    prop_addr = f.object->props + prop->offset;
    const bool value = *prop_addr > f.code[12];
    f.ip = 14;
    put_bool(result ? result : discard_, value);
}

[[gnu::noinline]] void Vm::execute_call_body(const FastBody& body, Frame& f, uint8_t* result) {
    const auto& p = body.operands;
    if (body.fn->fast_body >= WalkingOrStanding) {
        // Preserve the last lvalue and count the same expressions and Core
        // operators as the interpreter, including short-circuit skips. A byte
        // comparison is one native, two casts, a variable and a constant.
        auto read = [&](size_t index) {
            prop = p[index];
            prop_object = f.object;
            return prop_addr = f.object->props + prop->offset;
        };
        auto equal = [&](size_t index, int literal) {
            stats_.steps += 5;
            ++stats_.native_calls;
            return *read(index) == f.code[literal];
        };
        skipped_optional_ = false;
        bool value;
        switch (body.fn->fast_body) {
        case WalkingOrStanding: {
            stats_.steps += 5;  // two && and three ||
            stats_.native_calls += 5;
            bool walking = equal(0, 17);
            if (!walking) {
                stats_.steps += 2;  // BoolVariable + InstanceVariable
                walking = bool_get(p[1], read(1));
            }
            if (walking) {
                stats_.steps += 5;  // velocity <= walk speed + tolerance
                stats_.native_calls += 2;
                const float speed = mem_f32(read(2));
                walking = speed <= mem_f32(read(3)) + mem_f32(f.code + 45);
            }
            value = (walking && equal(4, 66)) || equal(5, 83) || equal(6, 100);
            f.ip = 103;
            break;
        }
        default:  // MeleeMove
            stats_.steps += 2;
            stats_.native_calls += 2;
            value = equal(0, 14) || equal(1, 30) || equal(2, 47);
            f.ip = 50;
            break;
        }
        put_bool(result ? result : discard_, value);
        return;
    }
    // Keep expressions with native and virtual calls on their original call
    // sites. This retains argument evaluation, short-circuiting, native
    // dispatch, casts, float rounding, and VM scratch-address semantics.
    const auto eval = [&](int at, void* dst) {
        f.ip = at;
        step(f, f.object, static_cast<uint8_t*>(dst));
    };
    const auto condition = [&](int at) {
        uint32_t value = 0;
        eval(at, &value);
        return value != 0;
    };
    const auto local = [&](Property* field) {
        prop = field;
        prop_object = nullptr;
        return prop_addr = f.locals + field->offset;
    };
    const auto assign = [&](Property* field, int from) {
        length_target_ = nullptr;
        auto* address = local(field);
        eval(from, address);
    };
    const auto assign_bool = [&](Property* field, int from) {
        auto* address = local(field);
        bool_set(field, address, condition(from));
    };
    const auto ret = [&](int at) {
        if (result) {
            eval(at, result);
        } else {
            auto* rp = body.fn->return_prop;
            std::memset(discard_, 0, rp ? size_t(rp->size()) : 16);
            eval(at, discard_);
            if (rp) prop_destroy(rp, discard_);
        }
    };
    switch (body.fn->fast_body) {
    case Angle:
        if (condition(3)) {
            assign(p[1], 50);  // both lengths equal zero
        } else if (condition(61)) {
            assign(p[2], 108); // Normal(v2), then Normal(v1)
            assign(p[3], 129);
            assign(p[1], 150); // Acos(dot(v1, v2))
            assign(p[0], 190); // cross with the cooked up vector
            assign(p[0], 224);
            assign(p[4], 245);
            if (condition(268)) eval(282, discard_);
        } else {
            assign(p[1], 313); // only one length is zero, or a comparison failed
        }
        ret(319);
        break;
    case StepInfo:
        if (condition(3)) {
            length_target_ = nullptr;
            auto* info = local(p[0]);
            prop = p[2];
            prop_addr += p[2]->offset;
            put_object(info + p[2]->offset, nullptr);
            ret(85);
            break;
        }
        assign(p[1], 104);
        {
            auto* info = f.locals + p[0]->offset;
            auto* step_info = f.locals + p[1]->offset;
            eval(194, info + p[2]->offset);
            bool_set(p[3], info + p[3]->offset, bool_get(p[8], step_info + p[8]->offset));
            for (size_t i = 4; i <= 6; ++i)
                prop_copy(p[i], info + p[i]->offset, step_info + p[i + 5]->offset);
            length_target_ = nullptr;
            local(p[0]);
            prop = p[7];
            prop_addr += p[7]->offset;
            eval(462, info + p[7]->offset);  // component Bounds.Origin, including None handling
        }
        ret(533);
        break;
    case ValidRange:
        assign(p[0], 10);
        assign(p[1], 59);
        assign(p[2], 101);
        assign(p[3], 152);
        assign(p[4], 211);
        assign_bool(p[5], 266);
        assign_bool(p[6], 399);
        ret(422);
        break;
    case InSight:
        assign(p[0], 19);
        ret(condition(41) ? 205 : 207);
        break;
    case CanSee:
        bool_set(p[0], local(p[0]), false);
        if (condition(29)) bool_set(p[0], local(p[0]), true);
        (void)local(p[1]);  // the occlusion flag was already checked
        ret(367);
        break;
    case InitAPC:
        (void)condition(3);  // AlicePC is already assigned, so no iterator
        ret(68);
        break;
    }
}

void Vm::check_fast_body(const FastBody& body, Frame& f, uint8_t* result) {
    // A discarded ME predicate still has a four-byte value to compare.
    if (!result && body.fn->fast_body >= WalkingOrStanding) result = discard_;
    Frame copy = f;
    std::vector<uint8_t> locals(body.fn->props_size);
    copy.locals = locals.data();
    const auto* rp = body.fn->return_prop;
    const bool local_result = result && rp && result == f.locals + rp->offset;
    std::vector<uint8_t> return_buffer(result && !local_result && rp ? rp->size() : 0);
    uint8_t* alternate_result = !result ? nullptr : local_result ? copy.locals + rp->offset :
                                return_buffer.empty() ? nullptr : return_buffer.data();

    const auto release = [&] {
        if (!return_buffer.empty()) prop_destroy(rp, return_buffer.data());
        struct_destroy(body.fn, copy.locals);
    };
    const auto record = [&](const std::string& field) {
        ++fast_path_stats_.mismatches;
        if (fast_path_stats_.details.size() < 60)
            fast_path_stats_.details.push_back(body.fn->path() + " " + field);
    };
    try {
        struct_copy(body.fn, copy.locals, f.locals);
        if (!return_buffer.empty()) prop_copy(rp, alternate_result, result);
        auto* initial_prop = prop;
        auto* initial_addr = prop_addr;
        auto* initial_object = prop_object;
        auto* initial_length = length_target_;
        auto* initial_inner = length_inner_;
        const bool initial_optional = skipped_optional_;
        const auto initial_stats = stats();
        interpret_body(f, result);
        ++fast_path_stats_.runs;
        ++fast_path_stats_.by_body[body.fn->fast_body];
        auto* script_prop = prop;
        auto* script_addr = prop_addr;
        auto* script_object = prop_object;
        auto* script_length = length_target_;
        auto* script_inner = length_inner_;
        const bool script_optional = skipped_optional_;
        const auto script_stats = stats();
        const auto script_log_size = log_.size();

        prop = initial_prop;
        prop_addr = initial_addr;
        prop_object = initial_object;
        length_target_ = initial_length;
        length_inner_ = initial_inner;
        skipped_optional_ = initial_optional;
        fast_path_replay_ = true;
        try {
            fold_steps();
            stats_ = initial_stats;
            execute_fast_body(body, copy, alternate_result);
            if (body.fn->fast_body >= WalkingOrStanding) {
                fold_steps();
                if (stats_.steps != script_stats.steps || stats_.native_calls != script_stats.native_calls ||
                    stats_.calls != script_stats.calls) record("instruction counts");
                if (copy.ip != f.ip || prop != script_prop || prop_addr != script_addr ||
                    prop_object != script_object || skipped_optional_ != script_optional) record("VM state");
            }
            if (result && rp) {
                // A Bool expression returns a whole word. Packed storage
                // inside locals is compared one declared bit at a time.
                const bool equal = rp->pk == PropKind::Bool
                    ? std::memcmp(result, alternate_result, rp->size()) == 0
                    : same_property(rp, result, alternate_result);
                if (!equal) record("return");
            }
            for (auto* field : body.fn->own_props) {
                if (!same_property(field, f.locals + field->offset, copy.locals + field->offset))
                    record("local " + names().str(field->name));
            }
        } catch (const VmError& error) {
            record(error.message);
        }
        fast_path_replay_ = false;
        fold_steps();
        stats_ = script_stats;
        log_.resize(script_log_size);
        prop = script_prop;
        prop_addr = script_addr;
        prop_object = script_object;
        length_target_ = script_length;
        length_inner_ = script_inner;
        skipped_optional_ = script_optional;
    } catch (...) {
        fast_path_replay_ = false;
        release();
        throw;
    }
    release();
}

}  // namespace amr
