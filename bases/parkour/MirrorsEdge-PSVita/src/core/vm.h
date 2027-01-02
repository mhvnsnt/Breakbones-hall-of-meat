// UnrealScript interpreter over the memory-layout bytecode (script.h).
//
// Behaviour follows UE3's script VM as observed in the game's bytecode:
// expressions write their value into a caller-supplied result buffer with
// assignment semantics; variable expressions also publish their address
// (prop_addr/prop) so assignments, out parameters and natives taking
// references can write through it; native functions read their own
// parameters from the caller's code stream; optional parameter defaults are
// EX_DefaultParmValue tokens at the start of the callee, run during the call
// setup; a function returns by evaluating its EX_Return expression straight
// into the caller's result.
//
// Unimplemented tokens and natives raise VmError: nothing is silently stubbed.
#pragma once

#include <array>
#include <bitset>
#include <cstdint>
#include <string_view>
#include <cstring>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "linker.h"
#include "props.h"
#include "script.h"

namespace amr {

class Vm;
class World;
struct MeNativeState;
struct Frame;
enum class CoreOp : uint8_t;

struct VmError {
    std::string message;
};

struct OutParm {
    Property* prop;
    uint8_t* addr;
    OutParm* next;
};

struct Frame {
    Struct* node = nullptr;       // function or state whose code runs
    Object* object = nullptr;     // self
    const uint8_t* code = nullptr;
    int32_t ip = 0;               // offset into code
    int32_t code_size = 0;
    uint8_t* locals = nullptr;
    Frame* prev = nullptr;
    OutParm* out_parms = nullptr;
    // Native called from an event (no caller code): parameters are read from
    // `locals` in declaration order.
    bool parm_buffer = false;
    uint8_t operand_width = 0;  // 4 for PC, 8 for console, 0 for externally supplied frames
    size_t next_parm = 0;
    const uint8_t* raw = nullptr;  // Struct::script when `code` is its decoded copy
    const uint8_t* script() const { return raw ? raw : code; }
};

// One entry of the PushState/PopState stack (UE3 FStateFrame::FPushedState,
// minus the Node pointer: our script frames are separate from StateFrame).
struct PushedState {
    State* state = nullptr;
    State* node = nullptr;
    int32_t code_offset = -1;
};

// Script-visible state of an object: current state and its code position.
struct StateFrame {
    Vm* owner = nullptr;
    StateFrame* next_owner = nullptr;
    State* state = nullptr;       // current state (nullptr: the class itself)
    State* node = nullptr;        // state whose script holds the code position (a super state for inherited labels)
    int32_t code_offset = -1;     // position in node->script, -1 when no state code runs
    // Lifecycle probe overrides made by Enable/Disable, reset on state change.
    uint64_t enabled_lifecycle_probes = 0, disabled_lifecycle_probes = 0;
    bool ending_state = false;    // suppresses reentrant EndState on this object
    bool state_changed = false;   // set by a completed transition to a named state
    uint32_t epoch = 0;           // bumped when the state code position is replaced
    // Position in the statement that runs now, already past the calls it has
    // made; null between statements and once the position has been replaced.
    const int32_t* running_ip = nullptr;
    void replaced() {
        ++epoch;
        running_ip = nullptr;
    }
    // Latent action (Sleep, FinishAnim, MoveTo...): polled each tick with the
    // frame time, returns true when it has finished.
    // UE3 exposes the poll opcode to Controller.InLatentExecution.
    int32_t latent_id = 0;
    std::function<bool(float)> latent;
    // What `latent` uses without a script property that names it.
    std::array<Object*, 2> latent_objects{};
    void clear_latent() {
        latent = nullptr;
        latent_objects = {};
        latent_id = 0;
    }
    std::vector<PushedState> stack;
};

enum class VmFastPath { Off, On, Check };
bool parse_vm_fastpath(std::string_view value, VmFastPath& mode);

struct VmFastPathStats {
    uint64_t runs = 0;
    uint64_t mismatches = 0;
    static constexpr size_t body_count = 12;  // slot zero is unused
    std::array<uint64_t, body_count> by_body{};
    std::vector<std::string> details;
};

// Which form of the bytecode runs (vm_decoded.h). The original one is the reference.
enum class VmCode : uint8_t { Original, Decoded };

struct VmDecodedStats {
    size_t scripts = 0;
    size_t bytes = 0;       // held now, headers included
    size_t refused = 0;     // left in their original form
    size_t tokens = 0;      // of the decoded scripts
    size_t original = 0;    // those without a decoded form
    size_t retired = 0;     // replaced, and kept until no script runs
};

struct VmStats {
    uint64_t steps = 0;
    uint64_t calls = 0;
    uint64_t native_calls = 0;
    int max_depth = 0;
};

// Run every script in its original form. Host: ME_VM_ORIGINAL=1.
extern bool vm_original_code;
// Calls between decoded scripts as before vm_decoded.h listed the parameters: ME_CALLS_SLOW=1 on
// the host, calls_slow.flag on the console.
extern bool calls_slow;
// Contexts and calls by name the longer way: ME_CONTEXT_SLOW=1, context_slow.flag.
extern bool context_slow;

struct VmTrace;

// How often something may have moved or switched what a sweep meets: C++ entered a script, a script called a native that is
// not one of the still ones (FUNC_Still), or it stored into a collision flag. The walk test of a guard keeps its sweeps by it.
extern uint64_t world_touches;

class Vm {
public:
    explicit Vm(Linker& lk);
    ~Vm();
    Vm(const Vm&) = delete;
    Vm& operator=(const Vm&) = delete;

    Linker& linker() { return lk_; }

    // Registers a native by function path ("Core.Object.Add_IntInt"). The
    // function must exist and be FUNC_Native. Returns false if not found.
    bool register_native(const std::string& path, NativeFn fn);
    // natives_core.cpp. `owner` is the class path holding the natives
    // ("Core.Object" in the game; tests use a synthetic class).
    void register_core_natives(const std::string& owner = "Core.Object");
    size_t native_count() const { return by_func_.size(); }
    NativeFn native_of(const Function* fn) const;

    // ProcessEvent equivalent: calls `fn` on `self` with a parameter buffer of
    // fn->props_size bytes laid out by the linker. The return value (if any)
    // is left at parms + return_prop->offset. Throws VmError.
    void call(Object* self, Function* fn, uint8_t* parms, bool native_buffer = false);
    // Finds the function by name on self (state first, then class chain).
    Function* find_function(Object* self, Name name, bool global_only = false) const;

    struct TickTarget {
        Function* fn = nullptr;
        bool empty = false;
    };
    // Specialized event cache; the current class/state pointers are checked
    // on every access, including after GotoState, PushState and PopState.
    TickTarget tick_target(Object* self) const;

    // Object creation for EX_New and tests: allocates property storage and
    // copies the class defaults.
    // The values are those of `model`, an object of the same class, or else
    // the defaults of the class. The archetype stays the default object.
    // `left_out`: an array that the new object does not take over from the model.
    Object* new_object(Class* cls, Object* outer, Name name, const Object* model = nullptr,
                       const Property* left_out = nullptr);
    // For ordering live snapshots only. Slot recycling and VM compaction
    // can change these ranks, so never store one in a persistent index.
    uint64_t object_order(const Object* object) const;
#ifndef ME_VITA
    // Script instances live outside the linker export table.
    template<class Visitor> void visit_created(Visitor visit) const {
        for (const auto& object : created_) if (object) visit(static_cast<const Object&>(*object));
    }
#endif
    ObjectSet unload_candidates(ObjectSet exports) const;
    ObjectSet unload_objects(ObjectSet exports);
    // Departure tracking (departures.h). Call note_lifetime again after giving
    // an object of new_object() another outer or archetype.
    void note_lifetime(Object* object);
    // Linker::track_departures starts this.
    void track_departures();
    // Around script that spawns what is given to a streamed level afterwards.
    struct LeavingSpawn {
        explicit LeavingSpawn(Vm& vm) : vm(vm) { ++vm.leaving_spawns_; }
        ~LeavingSpawn() { --vm.leaving_spawns_; }
        LeavingSpawn(const LeavingSpawn&) = delete;
        Vm& vm;
    };
    // Frees script-made objects that no survivor refers to. The listeners run
    // first, as for an unload.
    void free_objects(const ObjectSet& removed);
    template <class Fn> void for_each_created(Fn&& fn) { for (const auto& o : created_) fn(*o); }
    size_t created() const { return created_.size(); }
    void visit_latent_objects(const Object* o, const std::function<void(Object*)>& visit) const;
    void visit_latent_owners(const std::function<void(Object*)>& visit) const;
    bool at_unload_safe_point() const { return !depth_ && !state_frame_ && !stack_top_; }
    void invalidate_unload_caches();
    // Called by unload_objects with the final set of objects that are about
    // to be freed (runtime subobjects included), before anything is freed.
    // Caches keyed by Object* must drop those keys here: an address can be
    // reused by the next allocation.
    using UnloadListener = std::function<void(const ObjectSet&)>;
    uint32_t add_unload_listener(UnloadListener listener);
    void remove_unload_listener(uint32_t id);

    // State support used by GotoState / IsInState natives.
    StateFrame& state_of(Object* o);
    bool set_lifecycle_probe(Object* o, Name event, bool enabled);
    bool is_event_probed(const Object* o, Name event) const;
    const StateFrame* current_state_frame(const Object* o) const { return state_frame_of(o); }
    void goto_state(Object* self, Name state, Name label, bool force_events, bool keep_stack);
    enum class GotoResult { Success, NotFound, Preempted };
    GotoResult goto_state_core(Object* self, Name state, bool force_events, bool keep_stack);
    bool goto_label(Object* self, Name label);
    // Runs the object's state code for one tick (AActor::ProcessState).
    void process_state(Object* self, float dt);
    // Frame of the state code being run by process_state (latent natives attach to it).
    Frame* state_frame() const { return state_frame_; }
    // Core.Object.PushState / PopState: the pushed-state stack of the object,
    // with the PausedState/PushedState and PoppedState/ContinuedState events.
    void push_state(Object* self, Name state, Name label);
    void pop_state(Object* self, bool pop_all);

    void configure_fast_paths(VmFastPath mode);
    const VmFastPathStats& fast_path_stats() const { return fast_path_stats_; }

    // Each Kismet instance consumes this generation independently.
    uint64_t output_links_epoch() const { return output_links_epoch_; }
    const VmStats& stats() const { fold_steps(); return stats_; }

    // Takes effect for the calls that start afterwards.
    void configure_code(VmCode mode) { code_mode_ = mode; }
    VmCode code_mode() const { return code_mode_; }
    const VmDecodedStats& decoded_stats() const { return decoded_stats_; }
    // Operands name objects by address. Whoever frees or renumbers an object
    // that a script outside a streamed level can name calls this. Those of
    // streamed levels keep their number.
    void forget_decoded();
    const std::set<std::string>& missing_natives() const { return missing_; }
    // What a script error does. Strict, as every test and tool wants it: a call of a native that
    // is not here throws, and the first error of a script ends the view of the player. The program
    // of the player turns this off: such a native takes its arguments and answers nothing, and the
    // game goes on. World::script_errors() has the names in both.
    void set_strict(bool strict) { strict_ = strict; }
    bool strict() const { return strict_; }
    // A script may ask such a native again and again until it answers. More calls than this in one
    // tick stop the function. The PC has no limit of its own (0x0113FEF0 only jumps).
    static constexpr int kAbsentCalls = 10000;
    std::vector<std::string>& log() { return log_; }

    // --- Interface used by natives (the P_GET family) ---
    void step(Frame& f, Object* ctx, uint8_t* result);
    int32_t get_int(Frame& f);
    float get_float(Frame& f);
    bool get_bool(Frame& f);
    uint8_t get_byte(Frame& f);
    Name get_name(Frame& f);
    Object* get_object(Frame& f);
    std::string get_str(Frame& f);
    void get_struct(Frame& f, void* out, size_t size);   // POD structs (Vector, Rotator...)
    // Reference parameter: evaluates into `temp` and returns the variable's
    // address when the expression is a variable, else `temp`.
    uint8_t* get_ref(Frame& f, uint8_t* temp, Property** prop_out = nullptr);
    // Optional parameter: true if the caller passed a value.
    bool last_parm_given() const { return !skipped_optional_; }
    void finish(Frame& f);  // P_FINISH: consumes EX_EndFunctionParms
    // Iterator natives (foreach): reads the loop end offset and runs the loop
    // body once per successful `advance()`. A template so a native's lambda is
    // called directly instead of through a heap-allocated std::function.
    template <typename Advance>
    void iterate(Frame& f, Advance&& advance) {
        const int32_t exit = iterator_exit(f);
        const int32_t start = f.ip;
        uint8_t scratch[256];
        for (;;) {
            if (!advance()) {
                f.ip = exit;
                return;
            }
            uint8_t b;
            while ((b = f.code[f.ip]) != EX_IteratorPop && b != EX_IteratorNext) {
                if (b == EX_EndFunctionParms)
                    fail(&f, "stray EX_EndFunctionParms in an iterator body");
                std::memset(scratch, 0, sizeof scratch);
                step(f, f.object, scratch);
                if (f.ip >= f.code_size) fail(&f, "iterator body ran off the code");
            }
            ++f.ip;
            if (b == EX_IteratorNext) f.ip = start;
            else return;  // break or return inside the loop
        }
    }
    uint16_t read_u16(Frame& f);
    [[noreturn, gnu::cold, gnu::noinline]] void fail(const Frame* f, const std::string& msg);
    [[noreturn, gnu::cold, gnu::noinline]] void fail(const Frame* f, const char* msg);
    void warn(const Frame& f, const std::string& msg);

    // Address/property of the last variable expression (GPropAddr/GProperty).
    uint8_t* prop_addr = nullptr;
    Property* prop = nullptr;
    Object* prop_object = nullptr;

    double now = 0.0;  // game time in seconds, advanced by the host loop
    World* world = nullptr;  // set by World's constructor; engine natives need it
    // Each store of a script into a field of an object goes through here, and so does each
    // address of a field that a callee may write to. Any new form of store has to call it, see
    // the unit case watched_fields_hear_every_store.
    void wrote(Object* owner, const Property* p) { if (p && p->watched) field_written(owner, p, false); }
    // An out parameter: the function that borrows the field stores into it later, while it runs.
    void lent(Object* owner, const Property* p) { if (p && p->watched) field_written(owner, p, true); }
    [[gnu::noinline, gnu::cold]] void field_written(Object* owner, const Property* p, bool lent);
    MeNativeState* me_state = nullptr;  // owned by the active PC session only

private:
    friend Object::~Object();
    friend class Linker;
    // Keep counters and native dispatch next to the VM's current lvalue,
    // before the large lookup caches (short addressing offsets on Thumb-2).
    // The decoded path counts in one word; stats() adds it to the total.
    mutable uint32_t steps_ = 0, natives_ = 0;
    mutable VmStats stats_;
    void fold_steps() const {
        stats_.steps += steps_;
        stats_.native_calls += natives_;
        steps_ = natives_ = 0;
    }
    Linker& lk_;
    const Name output_links_name_;
    uint64_t output_links_epoch_ = 0;
    std::vector<NativeFn> by_index_;
    std::vector<CoreOp> inline_core_by_index_;
    bool skipped_optional_ = false;
    // On while the element of a list is worked out under a member, list[i].x. Such a list never grows, read or written.
    // It stays on for all that runs below, as on the PC: its index, and the functions that the index calls.
    bool fixed_lists_ = false;
    struct MemberBase {
        bool& fixed;
        const bool before = fixed;
        MemberBase(Vm& vm, uint8_t token) : fixed(vm.fixed_lists_) { if (token == EX_DynArrayElement) fixed = true; }
        ~MemberBase() { fixed = before; }
    };
    StateFrame* state_frame_of(const Object* o) const {
        for (StateFrame* sf = o ? o->state : nullptr; sf; sf = sf->next_owner)
            if (sf->owner == this) return sf;
        return nullptr;
    }
    void forget_state(Object* o);
    ObjectSet unload_unmarked(ObjectSet removed);
    // The state whose functions a call by name sees first, null for the class alone.
    const State* dispatch_state(const Object* o) const {
        const StateFrame* sf = state_frame_of(o);
        return sf && sf->state != o->cls ? sf->state : nullptr;
    }
    Function* resolve_function(const Class* cls, const State* state, Name name) const;
    Function* virtual_function(Frame& f, Object* self, Name name, bool global_only);
    int32_t iterator_exit(Frame& f);
    [[gnu::noinline]] void step_native(Frame& f, Object* ctx, uint8_t* result);
    [[gnu::noinline]] void step_token(Frame& f, Object* ctx, uint8_t token, uint8_t* result);
    [[gnu::noinline]] void step_cold(Frame& f, Object* ctx, uint8_t token, uint8_t* result);
    [[gnu::noinline]] uint8_t* unlinked_instance_operand(Frame& f, Object* ctx, const Property* p);
    [[gnu::noinline]] void none_context(Frame& f, uint8_t* result, int32_t receiver_ip);
    [[gnu::noinline]] void missing_assignment(Frame& f, Object* ctx);
    [[gnu::noinline]] void copy_struct_member(Frame& f, Object* ctx, uint8_t* result,
                                             const Struct* type, Property* member);
    [[gnu::cold, gnu::noinline]] void missing_indexed_native(Frame& f, Object* self, int index, uint8_t* result);
    [[gnu::cold, gnu::noinline]] void missing_native(const Frame* f, const Function* fn);
    [[gnu::cold, gnu::noinline]] void answer_nothing(Frame& f, Object* self, const Function* fn, uint8_t* result);
    [[noreturn, gnu::cold, gnu::noinline]] void missing_virtual(Frame& f, Object* self, Name name);
    [[noreturn, gnu::cold, gnu::noinline]] void synthesized_operand(Frame& f, const Object* o);
    void call_function(Frame& caller, Object* self, Function* fn, uint8_t* result);
    void call_native(Frame& caller, Object* self, Function* fn, uint8_t* result);
    void process_internal(Frame& f, uint8_t* result);
    void interpret_body(Frame& f, uint8_t* result);
    void assign_length(Frame& f, Object* ctx);
    void array_element(Frame& f, int32_t index, uint8_t* result);
    // Points the frame at the code of `node`: decoded once it has run often enough.
    void bind_code(Frame& f, Struct* node) {
        f.node = node;
        f.code = node->script.data();
        f.code_size = int32_t(node->script.size());
        if (code_mode_ == VmCode::Decoded) bind_decoded(f, node);
    }
    void bind_decoded(Frame& f, Struct* node);
    bool decode(Struct* node);
    template <int W> bool decode_as(Struct* node);
    // Expression of a decoded frame; W is the width of an object operand.
    template <int W> void run(Frame& f, Object* ctx, uint8_t* result);
    void run_any(Frame& f, Object* ctx, uint8_t* result);
    template <int W> uint32_t value(Frame& f, Object* ctx);
    template <int W> uint8_t byte_value(Frame& f, Object* ctx);
    template <int W> Object* object_value(Frame& f, Object* ctx);
    template <int W> bool logical(Frame& f, bool conjunction);
    template <int W> uint8_t* local_address(Frame& f, const uint8_t* operand);
    template <int W, int Bytes> uint8_t* instance_address(Frame& f, Object* ctx, const uint8_t* operand);
    template <int W> void run_body(Frame& f, uint8_t* result);
    template <int W> void call_named(Frame& f, Object* ctx, const uint8_t* at, uint8_t* result);
    template <int W> void call_address(Frame& f, Object* ctx, const uint8_t* at, uint8_t* result);
    void call_native_address(Frame& f, Object* ctx, Function* fn, uint8_t* result);
    template <int W> void call_any(Frame& caller, Object* self, Function* fn, uint8_t* result);
    template <int W> void call_decoded(Frame& caller, Object* self, Function* fn, DecodedScript& script,
                                       uint8_t* result);
    [[gnu::noinline]] void surplus_argument(Frame& caller, Object* self, Function* fn, int argument);
    [[gnu::noinline]] void default_locals(const Function* fn, uint8_t* locals);
    void end_arguments(Frame& f) {
        if (f.code[f.ip] == EX_EndFunctionParms) ++f.ip;
        else finish(f);
    }
    [[noreturn, gnu::cold, gnu::noinline]] void no_storage(Frame& f);
#ifndef ME_VITA
    // Writes a digest of each script call to ME_VM_TRACE (vm_trace.cpp).
    void open_trace();
    void close_trace();
    void trace_call(const Function* fn, const Object* self, const uint8_t* locals, const uint8_t* result);
    VmTrace* trace_ = nullptr;
#endif
    VmCode code_mode_ = VmCode::Original;
    uint32_t decoded_serial_ = 0;
    VmDecodedStats decoded_stats_;
    std::vector<DecodedScript*> retired_;  // replaced copies that a frame may still run
    void free_retired();
    struct FastBody {
        Function* fn = nullptr;
        int32_t required_bytes = 0;
        std::array<Property*, 12> operands{};
    };
    bool eligible_fast_body(const FastBody& body, Frame& f);
    void execute_fast_body(const FastBody& body, Frame& f, uint8_t* result);
    void execute_call_body(const FastBody& body, Frame& f, uint8_t* result);
    void check_fast_body(const FastBody& body, Frame& f, uint8_t* result);
    VmFastPath fast_path_mode_ = VmFastPath::Off;
    VmFastPathStats fast_path_stats_;
    std::array<FastBody, VmFastPathStats::body_count> fast_bodies_;
    bool me_fast_paths_pending_ = false;
    bool fast_path_replay_ = false;
    std::bitset<4096> core_native_indices_;
    Function* core_acos_ = nullptr;
    uint8_t* alloc_locals(int32_t size);
    void free_locals(uint8_t* p, int32_t size);
    Object* obj_at(Frame& f);
    Name name_at(Frame& f);
    Property* prop_at(Frame& f);
    void primitive_cast(Frame& f, Object* ctx, uint8_t kind, uint8_t* result);
    void dyn_array_op(Frame& f, Object* ctx, uint8_t tok, uint8_t* result);
    void zero_result(Property* p, uint8_t kind, uint8_t* result);

    std::unordered_map<Function*, NativeFn> by_func_;
    // Same index space, the Function each native belongs to: the profile names
    // a native by its own path, not by the script frame that called it.
    std::vector<const Function*> native_fn_by_index_;
    std::unordered_map<Object*, StateFrame> states_;
    std::vector<std::unique_ptr<Object>> created_;
    bool leaves(const Object* o) const;
    bool dies(const Object* o) const;
    std::vector<Object*> may_leave_;  // the created objects marked kMayLeave
    int leaving_spawns_ = 0;
    const Class* actor_class_ = nullptr;
    const Class* controller_class_ = nullptr;
    const Class* player_controller_class_ = nullptr;
    std::vector<uint8_t> stack_;
    size_t stack_top_ = 0;
    int depth_ = 0;
    Frame* state_frame_ = nullptr;
    // Result buffers for expressions whose value is discarded (statement
    // level, EX_Return with no caller result, EX_EatReturnValue). The evaluator
    // always writes the destination before anything reads it, so one buffer is
    // enough and a call no longer zeroes a kilobyte. Values that own memory are
    // still destroyed at the use site.
    uint8_t discard_[1024] = {};
    uint8_t state_scratch_[1024] = {};  // state code's frame locals/statements
    // Direct-mapped cache of the (class, state, name) -> function resolution
    // that every virtual and event call performs.
    struct FunctionCache {
        const Class* cls = nullptr;
        const State* state = nullptr;
        uint64_t name = 0;
        Function* fn = nullptr;
    };
    static constexpr size_t kFunctionCacheSize = 1u << 10;  // high 10 hash bits
    mutable FunctionCache function_cache_[kFunctionCacheSize];
    struct VirtualCache {
        const uint8_t* site = nullptr;
        FunctionCache target;
    };
    static constexpr uint32_t kVirtualSites = 512;
    VirtualCache virtual_cache_[kVirtualSites];
    uint32_t next_site_ = 0;
    struct TickCache {
        const Class* cls = nullptr;
        const State* state = nullptr;
        TickTarget target;
    };
    mutable TickCache tick_cache_[128];
    // Per-native call counts and time, only filled when perf::on. A slot is
    // allocated on the first call of that Function.
    // Per-native call counts and time live in perf.h: they outlive the linker
    // and are only filled when profiling is on.
    bool bind_native(const std::string& path, NativeFn fn, CoreOp op, bool core_registration = true);
    void run_native(const Function* fn, NativeFn nf, Frame& f, Object* self, uint8_t* result);
    // Assignment to a dynamic array's Length (EX_DynArrayLength as l-value).
    ScriptArray* length_target_ = nullptr;
    Property* length_inner_ = nullptr;
    std::set<std::string> missing_;
    bool strict_ = true;
    double absent_at_ = -1;  // the tick of the calls that absent_calls_ counts
    int absent_calls_ = 0;
    std::vector<std::string> log_;
    std::vector<std::pair<uint32_t, UnloadListener>> unload_listeners_;
    uint32_t next_unload_listener_ = 1;
};

uint32_t core_natives_random_draw();
uint32_t core_natives_swap_random(uint32_t state);  // of the stream of random_draw; gives back the one before
uint32_t core_natives_crt_rand();  // shared retail MSVC rand stream
uint32_t core_natives_crt_state();
uint32_t core_natives_projectile_rand();
uint32_t core_natives_noise_rand();
// A start of the game that is not a replay: UEngine::Init seeds rand() and the stream of the engine from the
// performance counter (0x00b1019b), and the sounds draw from rand() too.
void core_start_random(uint32_t counter);
void core_natives_seed(uint32_t seed);  // deterministic Rand/FRand for tests

// Helpers for natives.
struct Vec3 {
    float x, y, z;

    // Axis 0..2 selects a member. The three floats are not an array.
    float& component(unsigned axis) { return axis == 0 ? x : axis == 1 ? y : z; }
    float component(unsigned axis) const { return axis == 0 ? x : axis == 1 ? y : z; }
};
struct Rot3 { int32_t pitch, yaw, roll; };

inline void put_int(uint8_t* r, int32_t v) { std::memcpy(r, &v, 4); }
inline void put_float(uint8_t* r, float v) { std::memcpy(r, &v, 4); }
inline void put_bool(uint8_t* r, bool v) { uint32_t b = v ? 1u : 0u; std::memcpy(r, &b, 4); }
inline void put_byte(uint8_t* r, uint8_t v) { *r = v; }
inline void put_name(uint8_t* r, Name n) { std::memcpy(r, &n, sizeof n); }
inline void put_object(uint8_t* r, Object* o) { std::memcpy(r, &o, sizeof o); }
inline void put_str(uint8_t* r, const std::string& s) { str_set(*script_storage<ScriptArray>(r), s); }
inline void put_vec(uint8_t* r, Vec3 v) { std::memcpy(r, &v, sizeof v); }
inline void put_rot(uint8_t* r, Rot3 v) { std::memcpy(r, &v, sizeof v); }

}  // namespace amr
