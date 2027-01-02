// Optional recording of script-visible streaming on GOG 41238.
// Included inside recorder.cpp after the ordinary hook helper.
namespace stream_order {
using Visit = int(__thiscall*)(Obj*, float);
using StepOp = void(__thiscall*)(Obj*);
StepOp activate, deactivate, level_loaded;
Visit update;
EventFn actor_event;
Obj* info;
int time_offset = -1;
int output_offset = -1;
uint32_t output_mask;
int input_offset = -1;
uint32_t input_mask;
unsigned ordinal, tick;
float last_time = -1;
bool ready;

struct Level {
    Obj* descriptor;
    std::string package;
    int loaded, visible;
    uint32_t mask;
    int was_loaded = -1, was_visible = -1;
    unsigned pre = 0, post = 0;
};
std::vector<Level> levels;
unsigned counter() { return *reinterpret_cast<const unsigned*>(0x01ffd670); }

float stamp() {
    float time = at<float>(info, time_offset);
    if (time != last_time) { ++tick; last_time = time; }
    return time;
}
void record(const char* kind, const std::string& detail) {
    const auto t = stamp();
    logf("stream n=%u engine=%u world=%u t=%.7f counter=%u %s %s",
         ++ordinal, g_frame, tick, t, counter(), kind, detail.c_str());
}
void sample(const char* where) {
    for (auto& level : levels) {
        auto* d = level.descriptor;
        int loaded = at<Obj*>(d, level.loaded) != nullptr;
        int visible = !!(at<uint32_t>(d, level.visible) & level.mask);
        if (level.was_loaded == loaded && level.was_visible == visible) continue;
        level.was_loaded = loaded;
        level.was_visible = visible;
        record("state", level.package + " loaded=" + std::to_string(loaded) +
               " visible=" + std::to_string(visible) + " at=" + where);
    }
}
int impulse(Obj* op, const char* field, int offset, uint32_t mask, int index) {
    int pos = g_ref.prop(op, field);
    if (pos < 0 || !mask || offset < 0) return -1;
    auto& links = at<TArrayRaw>(op, pos);
    if (links.num <= index || !links.data) return -1;
    // Activated reads the second impulse at data + 0x2c (0xe0f1c5).
    // The first impulse is at +0x0c, so the input stride is 0x20.
    return !!(at<uint32_t>(reinterpret_cast<Obj*>(links.data), offset + 0x20 * index) & mask);
}
void __fastcall activated(Obj* op, void*) {
    sample("activate");
    int a = impulse(op, "InputLinks", input_offset, input_mask, 0);
    int b = impulse(op, "InputLinks", input_offset, input_mask, 1);
    record("activate", g_ref.path_of(op) + " input0=" + std::to_string(a) + " input1=" + std::to_string(b));
    activate(op);
    record("request", g_ref.name_of(op) + " unload=" + std::to_string(!!(at<uint32_t>(op, 0xfc) & 4)));
    sample("requested");
}
int __fastcall visited(Obj* op, void*, float dt) {
    sample("visit");
    unsigned before = counter();
    int done = update(op, dt);
    record("update", g_ref.name_of(op) + " before=" + std::to_string(before) +
           " done=" + std::to_string(done));
    sample("updated");
    return done;
}
void __fastcall deactivated(Obj* op, void*) {
    deactivate(op);
    int finished = impulse(op, "OutputLinks", output_offset, output_mask, 0);
    record("deactivate", g_ref.name_of(op) + " finished=" + std::to_string(finished));
    sample("deactivated");
}
void __fastcall loaded(Obj* op, void*) {
    sample("level-loaded");
    record("level-loaded", g_ref.path_of(op));
    level_loaded(op);
}
void __fastcall startup(Obj* self, void*, Obj* fn, void* params, void* result) {
    static const Name pre = g_ref.find_name("PreBeginPlay"), post = g_ref.find_name("PostBeginPlay");
    if (fn && ready) {
        const Name event = at<Name>(fn, g_ref.name);
        if (event.index == pre.index || event.index == post.index) {
            Obj* owner = self;
            while (at<Obj*>(owner, g_ref.outer)) owner = at<Obj*>(owner, g_ref.outer);
            auto root = g_ref.name_of(owner);
            for (auto& level : levels) {
                if (level.package != root) continue;
                unsigned& count = event.index == pre.index ? level.pre : level.post;
                if (++count == 1) {
                    sample("startup");
                    record(event.index == pre.index ? "pre" : "post", g_ref.path_of(self));
                }
                break;
            }
        }
    }
    actor_event(self, fn, params, result);
}

void link_mask(Obj* type, int& offset, uint32_t& mask) {
    for (auto* f = at<Obj*>(type, g_ref.children); f; f = at<Obj*>(f, g_ref.next)) {
        if (g_ref.name_of(f) != "bHasImpulse") continue;
        offset = at<int>(f, g_ref.offset);
        mask = at<uint32_t>(f, g_ref.mask);
    }
}
bool install() {
    int wi = g_ref.prop(g_pawn, "WorldInfo");
    if (wi < 0 || !g_ref.mask || !(info = at<Obj*>(g_pawn, wi))) return false;
    time_offset = g_ref.prop(info, "TimeSeconds");
    int streaming = g_ref.prop(info, "StreamingLevels");
    if (time_offset < 0 || streaming < 0) return false;
    auto& rows = at<TArrayRaw>(info, streaming);
    for (int i = 0; i < rows.num; ++i) {
        auto* d = reinterpret_cast<Obj*>(rows.data[i]);
        if (!d) continue;
        int name = g_ref.prop(d, "PackageName");
        int ptr = g_ref.prop(d, "LoadedLevel");
        uint32_t mask = 0;
        int flag = g_ref.prop(d, "bIsVisible", &mask);
        if (name < 0 || ptr < 0 || flag < 0 || !mask) {
            logf("stream descriptor %s fields %d %d %d %x", g_ref.name_of(d).c_str(), name, ptr, flag, mask);
            return false;
        }
        levels.push_back({d, g_ref.text(at<Name>(d, name)), ptr, flag, mask});
    }

    // Only the two class tables and three audited action slots in the
    // Flight blueprint, appendix A. Refuse an unexpected build/layout.
    auto& all = objects();
    Obj *multi = nullptr, *event = nullptr;
    std::vector<Obj*> actors;
    for (int i = 0; i < all.num; ++i) {
        auto* obj = reinterpret_cast<Obj*>(all.data[i]);
        if (!obj) continue;
        auto name = g_ref.name_of(obj);
        if (name == "Default__SeqAct_MultiLevelStreaming") multi = obj;
        if (name == "Default__SeqEvent_LevelLoaded") event = obj;
        if (name == "SeqOpInputLink" && g_ref.is_a(obj, "ScriptStruct")) link_mask(obj, input_offset, input_mask);
        if (name == "SeqOpOutputLink" && g_ref.is_a(obj, "ScriptStruct")) link_mask(obj, output_offset, output_mask);
        if (name == "Default__StaticMeshActor" || name == "Default__InterpActor" ||
            name == "Default__Trigger" || name == "Default__PathNode" ||
            name == "Default__TdTriggerVolume" || name == "Default__AmbientSound" ||
            name == "Default__TdTrigger" || name == "Default__PointLight") actors.push_back(obj);
    }
    if (input_offset != 12 || input_mask != 1 || !output_mask ||
        !multi || !event || at<uint32_t>(multi, 0) != 0x01c72ae8 ||
        at<uint32_t>(event, 0) != 0x01c79040) return false;
    auto* table = at<uint32_t*>(multi, 0);
    if (table[0x15c/4] != 0xe0f190 || table[0x158/4] != 0xe08a10 ||
        table[0x160/4] != 0xe08420 || at<uint32_t*>(event, 0)[0x15c/4] != 0xe066c0) return false;
    hook(multi, 0x15c/4, &activate, activated);
    hook(multi, 0x158/4, &update, visited);
    hook(multi, 0x160/4, &deactivate, deactivated);
    hook(event, 0x15c/4, &level_loaded, loaded);
    unsigned installed = 0;
    for (auto* actor : actors) {
        auto slot = at<uint32_t*>(actor, 0)[kProcessEvent];
        if (actor_event && slot != uint32_t(actor_event)) continue;
        hook(actor, kProcessEvent, &actor_event, startup);
        ++installed;
    }
    logf("stream ready descriptors=%u actor_classes=%u input=%d/%x output=%d/%x",
         unsigned(levels.size()), installed, input_offset, input_mask, output_offset, output_mask);
    ready = true;
    return true;
}
void observe(bool before) {
    static const bool enabled = !env(L"ORACLE_STREAM_ORDER").empty();
    if (!enabled) return;
    if (!ready && !install()) { logf("stream unsupported layout"); finish(85); }
    stamp();
    sample(before ? "begin" : "end");
}
}  // namespace stream_order
