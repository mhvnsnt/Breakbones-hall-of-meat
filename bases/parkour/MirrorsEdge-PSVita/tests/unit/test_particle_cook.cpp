#include <cstddef>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

#include "core/instance.h"
#include "core/particle_program.h"
#include "core/scenario.h"
#include "core/script.h"
#include "host/particle_cook.h"
#include "host/particle_material.h"
#include "host/particle_source.h"
#include "test.h"

using namespace amr;
using namespace amr::apt;

namespace {

std::unique_ptr<Package> load(const std::string& directory, const char* name) {
    std::string error;
    auto package = Package::load_file(directory + "/" + name + ".upk", Package::Mode::kStream, &error);
    if (!package) std::fprintf(stderr, "%s\n", error.c_str());
    CHECK(package);
    return package;
}

void check_distribution(const Image& image, uint32_t operation,
                        const Object* source, const char* name) {
    Reader op = image.record(Operations, operation);
    CHECK(image.string(op.u32()) == type_name(source));
    Reader raw = image.parameter(op.u32(), name);
    CHECK_EQ(raw.u32(), 1u);
    CHECK_EQ(raw.u8(), uint8_t(PropKind::Struct));
    CHECK(image.string(raw.u32()) == "RawDistributionFloat");
    CHECK_EQ(raw.u8(), 1u);
    Reader table = image.record(Tables, raw.u32());
    const Value source_raw = property(source, name);
    const Value source_table = source_raw.field("LookupTable");
    const int32_t count = source_table.array().num;
    CHECK(count > 0);
    CHECK_EQ(table.u32(), uint32_t(count));
    for (int32_t i = 0; i < count; ++i) {
        const float input = source_table.element(i).as<float>(PropKind::Float);
        const float result = table.f32();
        CHECK(std::memcmp(&input, &result, sizeof(float)) == 0);
    }
    CHECK(table.ok() && table.remaining() == 0);
    for (auto* field : {"Type", "Op", "LookupTableNumElements", "LookupTableChunkSize"})
        CHECK_EQ(raw.u8(), source_raw.field(field).as<uint8_t>(PropKind::Byte));
    for (auto* field : {"LookupTableTimeScale", "LookupTableStartTime"}) {
        const float input = source_raw.field(field).as<float>(PropKind::Float);
        const float result = raw.f32();
        CHECK(std::memcmp(&input, &result, sizeof(float)) == 0);
    }
}

size_t check_trail2(const Image& image, const Object* system, float tip, float base,
                    float distance, uint32_t cap, bool legacy = false) {
    if (!system) { CHECK(system); return 0; }
    for (uint32_t t = 1; t <= image.count(Templates); ++t) {
        Reader templ = image.record(Templates, t);
        if (templ.i32() != system->export_index + 1) continue;
        templ.skip(5 * 4);
        const uint32_t distances = templ.u32();
        templ.skip(size_t(distances) * 4);
        const uint32_t slots = templ.u32();
        size_t count = 0;
        for (uint32_t i = 0; i < slots; ++i) {
            const uint32_t slot_id = templ.u32();
            if (!slot_id) continue;
            Reader slot = image.record(Slots, slot_id);
            slot.skip(4 * 4);
            const uint32_t lods = slot.u32();
            for (uint32_t j = 0; j < lods; ++j) {
                Trail2 trail;
                if (!image.trail2(slot.u32(), &trail)) continue;
                CHECK(trail.render_as_blade);
                CHECK(trail.use_min_particle_distance);
                CHECK(!trail.loop_spawn);
                const std::array<float, 3> expected_tip{0, 0, legacy && i == 3 ? 40.0f : tip};
                const std::array<float, 3> expected_base{0, 0, legacy && i == 3 ? -10.0f : base};
                CHECK(trail.local_base_points[0] == expected_tip);
                CHECK(trail.local_base_points[1] == expected_base);
                CHECK_EQ(trail.min_particle_distance, distance);
                CHECK_EQ(trail.min_tessellation_distance, 0.0f);
                CHECK_EQ(trail.max_trails, 1u);
                CHECK_EQ(trail.max_particles_per_trail, cap);
                ++count;
            }
        }
        return count;
    }
    return 0;
}

} // namespace

TEST(particle_image_roundtrip_and_bad_identity) {
    RunConfig config;
    std::string config_error;
    CHECK(!config.particle_cook);
    CHECK(parse_run_config("particle_cook 1\n", &config, &config_error));
    CHECK(config.particle_cook);
    CHECK(!parse_run_config("particle_cook true\n", &config, &config_error));
    Records records;
    Writer w;
    w.u32(3);
    w.f32(-0.0f);
    w.f32(1.0f);
    w.f32(-1.0f);
    records[Tables].push_back(w.bytes);
    const auto bytes = encode(42, records);
    std::string error;
    Image image;
    CHECK(image.decode(bytes, 42, &error));
    Reader table = image.record(Tables, 1);
    CHECK_EQ(table.u32(), 3u);
    CHECK_EQ(table.u32(), 0x80000000u);
    CHECK_EQ(table.f32(), 1.0f);
    CHECK_EQ(table.f32(), -1.0f);
    CHECK(!image.decode(bytes, 43, &error));
    auto damaged = bytes;
    damaged.back() ^= 1;
    CHECK(!image.decode(damaged, 42, &error));
    damaged.pop_back();
    CHECK(!image.decode(damaged, 42, &error));
    // A valid checksum is insufficient when the section has bad references.
    Writer op;
    op.u32(123);
    op.u32(0);
    records[Operations].push_back(op.bytes);
    CHECK(!image.decode(encode(42, records), 42, &error));
}

TEST(particle_completion_template_delay) {
    struct SystemValues {
        ScriptArray emitters;
        float delay = 0, delay_low = 0;
        uint32_t use_range = 0;
    } system_values;
    struct RequiredValues {
        int32_t loops = 3;
        float duration = 1.0f, delay = 0.25f;
        uint32_t first_only = 0, recalc = 0;
    } required_values;
    struct LodValues { Object* required; Object* spawn; };
    struct SpawnValues { ScriptArray rate_table; uint8_t op, chunk; };
    Class system_class, emitter_class, lod_class, required_class, spawn_class;
    ScriptStruct raw;
    raw.kind = ObjKind::ScriptStruct;
    std::deque<Property> props;
    auto add = [&](Struct& owner, const char* name, PropKind kind, size_t offset,
                   size_t size, Object* ref = nullptr) {
        auto& p = props.emplace_back();
        p.name = names().make(name);
        p.kind = ObjKind::Property;
        p.pk = kind;
        p.offset = int32_t(offset);
        p.elem_size = int32_t(size);
        p.bool_mask = 1;
        p.ref = ref;
        owner.own_props.push_back(&p);
    };
    Property object_inner, float_inner;
    object_inner.kind = float_inner.kind = ObjKind::Property;
    object_inner.pk = PropKind::Object;
    object_inner.elem_size = sizeof(Object*);
    float_inner.pk = PropKind::Float;
    float_inner.elem_size = sizeof(float);
    add(system_class, "Emitters", PropKind::Array, offsetof(SystemValues, emitters),
        sizeof(ScriptArray), &object_inner);
    add(system_class, "Delay", PropKind::Float, offsetof(SystemValues, delay), sizeof(float));
    add(system_class, "DelayLow", PropKind::Float, offsetof(SystemValues, delay_low), sizeof(float));
    add(system_class, "bUseDelayRange", PropKind::Bool, offsetof(SystemValues, use_range), 4);
    add(emitter_class, "LODLevels", PropKind::Array, 0, sizeof(ScriptArray), &object_inner);
    add(lod_class, "RequiredModule", PropKind::Object, offsetof(LodValues, required), sizeof(Object*));
    add(lod_class, "SpawnModule", PropKind::Object, offsetof(LodValues, spawn), sizeof(Object*));
    add(required_class, "EmitterLoops", PropKind::Int, offsetof(RequiredValues, loops), 4);
    add(required_class, "EmitterDuration", PropKind::Float, offsetof(RequiredValues, duration), 4);
    add(required_class, "EmitterDelay", PropKind::Float, offsetof(RequiredValues, delay), 4);
    add(required_class, "bDelayFirstLoopOnly", PropKind::Bool, offsetof(RequiredValues, first_only), 4);
    add(required_class, "bDurationRecalcEachLoop", PropKind::Bool, offsetof(RequiredValues, recalc), 4);
    add(spawn_class, "Rate", PropKind::Struct, 0, sizeof(SpawnValues), &raw);
    add(raw, "LookupTable", PropKind::Array, 0, sizeof(ScriptArray), &float_inner);
    // A saved table always has its operation and its chunk size (rule-inherited-struct-members): here one constant.
    add(raw, "Op", PropKind::Byte, offsetof(SpawnValues, op), 1);
    add(raw, "LookupTableChunkSize", PropKind::Byte, offsetof(SpawnValues, chunk), 1);

    Object system, emitter, lod, required, spawn;
    float zeros[4]{};
    SpawnValues spawn_values{{zeros, 4, 4}, 1, 1};
    LodValues lod_values{&required, &spawn};
    Object* lod_slot = &lod;
    ScriptArray lods{&lod_slot, 1, 1};
    Object* emitter_slot = &emitter;
    system_values.emitters = {&emitter_slot, 1, 1};
    auto bind = [](Object& object, Class& cls, void* values) {
        object.cls = &cls;
        object.props = static_cast<uint8_t*>(values);
    };
    bind(system, system_class, &system_values);
    bind(emitter, emitter_class, &lods);
    bind(lod, lod_class, &lod_values);
    bind(required, required_class, &required_values);
    bind(spawn, spawn_class, &spawn_values);

    auto expect_time = [&](float seconds) {
        const auto d = classify_template(&system);
        CHECK(d.completion == Completion::TimeBound);
        CHECK_EQ(d.seconds, seconds);
        CHECK_EQ(d.draws, 0u);
    };
    system_values.delay = 0.5f;
    system_values.delay_low = 0.125f;
    expect_time(5.25f); // Three loops of 1 + 0.25 + 0.5.
    system_values.use_range = 1;
    const auto ranged = classify_template(&system);
    CHECK(ranged.completion == Completion::LifetimeScalar);
    CHECK_EQ(ranged.seconds, 0.0f);
    CHECK_EQ(ranged.draws, uint32_t(DrawDelay));

    system_values.use_range = 0;
    required_values.delay = 0;
    required_values.first_only = 1;
    expect_time(3.0f); // Shortened retail completion gate after rollover.
    system_values.delay = 3.0f;
    expect_time(4.0f); // The gate cannot shorten before the first rollover.
    required_values.recalc = 1;
    CHECK(classify_template(&system).completion == Completion::LifetimeScalar);
    required_values.loops = 1;
    expect_time(4.0f); // A single loop keeps both delay sources.
}

TEST(particle_material_resource_uses_counted_texture_refs) {
    amr::apt::Bytes tail;
    auto word = [&](uint32_t value) {
        for (int bit = 24; bit >= 0; bit -= 8) tail.push_back(uint8_t(value >> bit));
    };
    word(0); // CompileErrors.
    word(0); // Dependency map.
    word(0); // Maximum dependency length.
    for (unsigned i = 0; i < 4; ++i) word(0); // GUID.
    word(1); // UVs.
    word(2);
    word(744);
    word(uint32_t(-219));
    for (unsigned i = 0; i < 5; ++i) word(i == 2 ? 1 : 0);
    word(3); // Later resource data.
    std::vector<int32_t> refs;
    CHECK(material_resource_refs(Reader(tail.data(), tail.size()), &refs));
    CHECK(refs == std::vector<int32_t>({744, -219}));
    CHECK(!material_resource_refs(Reader(tail.data(), tail.size() - 12), &refs));
    tail[35] = 9; // Declared array count does not fit.
    CHECK(!material_resource_refs(Reader(tail.data(), tail.size()), &refs));
}

TEST(particle_retail_memory_glow_uses_sprite_mask) {
    const char* env = std::getenv("AMR_PARTICLE_DATA_DIR");
    CHECK(env);
    if (!env) return;
    Linker linker;
    for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                             "Startup", "AliceGame", "Chapter1_W1_VoT_05_S"}) {
        auto package = load(env, name);
        if (!package) return;
        linker.add_package(std::move(package));
    }
    CHECK(linker.link());
    CHECK(instantiate_all(linker, nullptr));
    Object* glow = linker.find("Memories.MemoryGlow_Mat");
    CHECK(glow);
    if (!glow) return;
    const auto material = resolve_particle_material(linker, glow);
    CHECK(material.resource_read);
    CHECK_EQ(material.blend, uint8_t(2));
    CHECK_EQ(material.textures.size(), size_t(2));
    if (material.textures.size() != 2) return;
    CHECK(material.textures[0]->path() == "Memories.MemoryGlow_Tex");
    CHECK(material.textures[1]->path() == "OakTreeGeared.RainbowSpecular");
    CHECK_EQ(material.resource_textures.size(), size_t(2));
    if (material.resource_textures.size() == 2) {
        CHECK(material.resource_textures[0] == material.textures[1]);
        CHECK(material.resource_textures[1] == material.textures[0]);
    }
}

TEST(particle_retail_cook_templates_distributions_and_materials) {
    const char* env = std::getenv("AMR_PARTICLE_DATA_DIR");
    CHECK(env);
    if (!env) return;
    Linker linker;
    for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                             "Startup", "AliceGame", "Chapter1_W1_VoT_05_NPC"}) {
        auto package = load(env, name);
        if (!package) return;
        linker.add_package(std::move(package));
    }
    CHECK(linker.link());
    CHECK(instantiate_all(linker, nullptr));
    for (auto name : {"P_NPC_Grunt_SpawnBubbles", "P_NPC_Grunt_Bubble_Death"}) {
        const Object* system = linker.find(std::string("FX_NPC_DoomGrunt.") + name);
        CHECK(system);
        if (system) {
            const auto deadline = classify_template(system);
            CHECK(deadline.completion == Completion::FullScalar);
            CHECK(deadline.reason.find("ParticleModuleKillHeight") != std::string::npos);
        }
    }
    const auto* system = linker.find("FX_NPC_Boltfly.P_NPC_Boltfly_ImpactMetal");
    CHECK(system);
    if (!system) return;
    const auto d = classify_template(system);
    CHECK(d.completion == Completion::TimeBound);
    CHECK_EQ(d.seconds, 1.0f);
    CHECK(classify_template(linker.find("FX_Wpn_VorpalBlade.Lv01.P_Wpn_VB_ImpactNPC_Lv01"))
          .completion == Completion::FullScalar);
    Object* dust = linker.find("FX_Wpn_VorpalBlade.M_FX_Dust01");
    CHECK(dust);
    const auto material = resolve_particle_material(linker, dust);
    CHECK(material.resource_read);
    CHECK(material.status == "native resource texture reference");
    CHECK_EQ(material.textures.size(), size_t(1));
    if (!material.textures.empty())
        CHECK(names().str(material.textures.front()->name) == std::string("T_FX_Dust01"));
    CHECK_EQ(material.blend, uint8_t(2));
    CHECK_EQ(material.lighting, uint8_t(2));

    std::map<Object*, ParticleMaterial> materials;
    const auto cooked = cook_package(linker, *system->package, materials);
    CHECK(cooked.omitted > 0 && cooked.tables > 0);
    const auto repeat = cook_package(linker, *system->package, materials);
    CHECK(repeat.bytes == cooked.bytes);
    Image image;
    std::string error;
    CHECK(image.decode(cooked.bytes, source_key(*system->package), &error));
    if (!error.empty()) return;
    Reader templ;
    for (uint32_t i = 1; i <= image.count(Templates); ++i) {
        Reader candidate = image.record(Templates, i);
        if (candidate.i32() == system->export_index + 1) {
            templ = candidate;
            break;
        }
    }
    CHECK(image.string(templ.u32()) == system->path());
    CHECK_EQ(templ.f32(), property(system, "WarmupTime").as<float>(PropKind::Float));
    CHECK_EQ(templ.u32(), uint32_t(Completion::TimeBound));
    CHECK_EQ(templ.f32(), 1.0f);
    templ.u32(); // Template parameters.
    const auto distances = property(system, "LODDistances");
    CHECK_EQ(templ.i32(), distances.array().num);
    for (int32_t i = 0; i < distances.array().num; ++i)
        CHECK_EQ(templ.f32(), distances.element(i).as<float>(PropKind::Float));
    const auto emitters = property(system, "Emitters");
    CHECK_EQ(templ.i32(), emitters.array().num);
    for (int32_t i = 0; i < emitters.array().num; ++i) {
        const auto* emitter = emitters.element(i).object();
        Reader slot = image.record(Slots, templ.u32());
        CHECK(emitter);
        if (!emitter) continue;
        CHECK(image.omits(uint32_t(emitter->export_index + 1)));
        CHECK(slot.u32() > 0); // Asset.
        const auto lods = property(emitter, "LODLevels");
        CHECK_EQ(slot.u32(), uint32_t(lods.array().num == 0));
        slot.skip(8); // Emitter and class names.
        CHECK_EQ(slot.i32(), lods.array().num);
        for (int32_t j = 0; j < lods.array().num; ++j) {
            const auto* lod = lods.element(j).object();
            Reader compiled = image.record(Lods, slot.u32());
            CHECK(image.omits(uint32_t(lod->export_index + 1)));
            CHECK((compiled.u32() & (1u << 16)) != 0);
            CHECK(compiled.u32() > 0); // Required op.
            check_distribution(image, compiled.u32(), property(lod, "SpawnModule").object(), "Rate");
            compiled.skip(12); // Type-data op, material, mesh.
            const auto modules = property(lod, "Modules");
            CHECK_EQ(compiled.i32(), modules.array().num);
            for (int32_t op = 0; op < modules.array().num; ++op) {
                const auto* module = modules.element(op).object();
                const uint32_t id = compiled.u32();
                CHECK(image.string(image.record(Operations, id).u32()) == type_name(module));
                if (is_a(module, "ParticleModuleLifetime"))
                    check_distribution(image, id, module, "Lifetime");
            }
        }
    }
    CHECK((templ.u32() & ~kCompletionDrawMask) == 0);
    CHECK_EQ(templ.u32(), 0u);
    CHECK(templ.ok() && !templ.remaining());
    for (auto* level : {"Hyst", "Lv01", "Lv02", "Lv03", "Lv04"}) {
        const auto* idle = linker.find(std::string("FX_Wpn_VorpalBlade.") + level +
                                       ".P_Wpn_VB_IdleFX_" + level);
        CHECK_EQ(check_trail2(image, idle, 15, -15, 10, 50), size_t(1));
        if (idle) CHECK(classify_template(idle).completion == Completion::FullScalar);
    }
    CHECK_EQ(check_trail2(image, linker.find("GFX_Weapons.VorpalBlade.VB_M_Trail_L4"),
                         35, -30, 10, 100, true), size_t(4));
    const auto* ink = linker.find("FX_NPC_DoomGrunt.P_NPC_Grunt_InkTrail_dot2");
    CHECK(ink);
    if (ink) {
        const auto ink_package = cook_package(linker, *ink->package, materials);
        Image ink_image;
        CHECK(ink_image.decode(ink_package.bytes, source_key(*ink->package), &error));
        CHECK_EQ(check_trail2(ink_image, ink, 100, -40, 20, 200), size_t(2));
    }
    const auto anim = classify_template(linker.find("FX_Wpn_VorpalBlade.Lv01.P_VB_BladeTrail_Lv01"));
    CHECK(anim.completion == Completion::NeverUnlessDeactivated);
    CHECK((anim.draws & (DrawRate | DrawRateScale | DrawBurstCount)) == 0);
    const auto hit = classify_template(linker.find("FX_NPC_DoomGrunt.P_NPC_miniGrunt_Dmg_01"));
    CHECK(hit.completion == Completion::LifetimeScalar);
    CHECK(hit.draws & DrawLifetime);
    const auto death = classify_template(linker.find("GFX_Alice.Death.DT_W_NPC"));
    CHECK(death.completion == Completion::LifetimeScalar);
    CHECK(death.reason.empty());
    CHECK((death.draws & (DrawRate | DrawRateScale)) == 0);
    const auto smoke = classify_template(linker.find("FX_NPC_DoomGrunt.P_NPC_Grunt_SmokeMain_Inter"));
    CHECK(smoke.draws & DrawRate);
}

// TV-0022-spawn-sources and the retail spawn-rate census. Check the same
// distributions both in the instantiated objects and after APT1 encoding.
TEST(particle_retail_spawn_sources_and_breakable_exports) {
    const char* data = std::getenv("AMR_PARTICLE_DATA_DIR");
    CHECK(data);
    if (!data) return;
    Linker linker;
    for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                             "Startup", "AliceGame", "Chapter1_W1_VoT_04_S",
                             "Chapter1_W1_VoT_05_NPC", "Chapter1_W1_VoT_05_S"}) {
        auto package = load(data, name);
        if (!package) return;
        linker.add_package(std::move(package));
    }
    CHECK(linker.link());
    CHECK(instantiate_all(linker, nullptr));
    std::map<Object*, ParticleMaterial> materials;
    std::map<const Package*, Image> images;
    auto programs = [&](const Object* system) {
        std::array<particles::Program, 2> result;
        CHECK(system);
        if (!system) return result;
        const auto* package = system->package;
        auto [image, inserted] = images.try_emplace(package);
        if (inserted) {
            auto cooked = cook_package(linker, *package, materials);
            std::string error;
            CHECK(image->second.decode(std::move(cooked.bytes), source_key(*package), &error));
        }
        result[0] = particles::decode(system);
        for (uint32_t t = 1; t <= image->second.count(Templates); ++t) {
            if (image->second.record(Templates, t).i32() != system->export_index + 1) continue;
            result[1] = particles::decode(image->second, t);
            break;
        }
        CHECK(result[1].path == system->path());
        return result;
    };
    auto scale_one = std::vector<float>{1, 1, 1, 1};
    auto zero = std::vector<float>{0, 0, 0, 0};
    struct Row {
        const char* path;
        size_t emitter, lod;
        int spawn;
        std::vector<float> rate, scale;
        uint8_t op;
        bool anim_trail;
        int burst;
    };
    const Row rows[] = {
        {"FX_Wpn_VorpalBlade.Lv01.P_VB_BladeTrail_Lv01", 0, 0, 36707,
         {20, 20, 20, 20}, scale_one, 1, true, 0},
        {"FX_NPC_DoomGrunt.P_NPC_Grunt_SpawnBubbles", 0, 0, 1250,
         {20, 20, 20, 20}, scale_one, 1, false, 0},
        {"FX_NPC_DoomGrunt.P_NPC_Grunt_SpawnBubbles", 0, 1, 1249,
         {10, 10, 10, 10}, scale_one, 1, false, 0},
        {"FX_NPC_DoomGrunt.P_NPC_Grunt_Bubble_Death", 0, 0, 1219,
         {20, 20, 20, 20}, scale_one, 1, false, 0},
        {"BR_Tears.BR_TearsA.BR_TearsA_Break_P", 0, 0, 1091, zero, scale_one, 1, false, 2},
        {"BR_Tears.BR_TearsA.BR_TearsA_Break_P", 2, 0, 1093, zero, zero, 1, false, 2},
        {"FX_NPC_DoomGrunt.P_NPC_Grunt_SmokeMain_Inter", 1, 0, 1239,
         {2, 5, 2, 5, 2, 5}, scale_one, 2, false, 0},
        {"GFX_Alice.Death.DT_W_NPC", 0, 0, 36767,
         {20, 20, 20, 20}, scale_one, 1, false, 0},
    };
    const Package* shells04 = nullptr;
    const Package* shells05 = nullptr;
    const Package* npcs = nullptr;
    for (const auto& pkg : linker.packages()) {
        if (pkg->name() == "Chapter1_W1_VoT_04_S") shells04 = pkg.get();
        if (pkg->name() == "Chapter1_W1_VoT_05_S") shells05 = pkg.get();
        if (pkg->name() == "Chapter1_W1_VoT_05_NPC") npcs = pkg.get();
    }
    CHECK(shells04 && shells05 && npcs);
    if (!shells04 || !shells05 || !npcs) return;
    for (const Row& row : rows) {
        const Object* system = row.spawn == 1091 || row.spawn == 1093
            ? linker.resolve(shells04, 1300) : linker.find(row.path);
        const auto* emitter = property(system, "Emitters").element(int32_t(row.emitter)).object();
        const auto* lod = property(emitter, "LODLevels").element(int32_t(row.lod)).object();
        const auto* spawn = property(lod, "SpawnModule").object();
        CHECK(spawn);
        if (!spawn) continue;
        CHECK_EQ(spawn->export_index + 1, row.spawn);
        CHECK(!property(spawn, "Rate").field("Distribution").object());
        for (const auto& program : programs(system)) {
            CHECK(program.slots.size() > row.emitter);
            if (program.slots.size() <= row.emitter) continue;
            const auto& lods = program.slots[row.emitter].lods;
            CHECK(lods.size() > row.lod);
            if (lods.size() <= row.lod) continue;
            const auto& decoded = lods[row.lod];
            CHECK(decoded.enabled && decoded.has_spawn);
            CHECK_EQ(decoded.anim_trail, row.anim_trail);
            CHECK(decoded.rate.valid() && decoded.rate_scale.valid());
            CHECK_EQ(decoded.rate.op, row.op);
            CHECK_EQ(decoded.rate.chunk, row.op);
            CHECK(decoded.rate.lookup == row.rate);
            CHECK(decoded.rate_scale.lookup == row.scale);
            CHECK_EQ(decoded.bursts.size(), row.burst ? size_t(1) : size_t(0));
            if (!decoded.bursts.empty()) {
                CHECK_EQ(decoded.bursts[0].time, 0.0f);
                CHECK_EQ(decoded.bursts[0].count, row.burst);
                CHECK_EQ(decoded.bursts[0].low, -1);
            }
        }
    }

    // Both placed snail-shell sets inherit their own package's export. The
    // step offset is in world units. No final-piece emitter is authored.
    for (const auto* package : {shells04, shells05}) {
        const bool early = package == shells04;
        const int first = early ? 260 : 62;
        const int last = early ? 265 : 70;
        const auto* system = linker.resolve(package, early ? 1300 : 588);
        const auto* archetype = linker.resolve(package, early ? 240 : 27);
        CHECK(system && archetype);
        for (int id = first; id <= last; ++id) {
            const auto* actor = linker.resolve(package, id);
            CHECK(actor && actor->archetype == archetype);
            const auto effect = property(actor, "BreakableSteps").element(0)
                .field("ParticleEmitters").element(0);
            CHECK(effect.field("Emitter").object() == system);
            const auto offset = effect.field("Offset");
            CHECK_EQ(offset.field("X").as<float>(PropKind::Float), 0.0f);
            CHECK_EQ(offset.field("Y").as<float>(PropKind::Float), 0.0f);
            CHECK_EQ(offset.field("Z").as<float>(PropKind::Float), 50.0f);
            if (!early && id == 62) {
                const auto location = property(actor, "Location");
                CHECK_EQ(location.field("X").as<float>(PropKind::Float) +
                         offset.field("X").as<float>(PropKind::Float), -153012.0f);
                CHECK_EQ(location.field("Y").as<float>(PropKind::Float) +
                         offset.field("Y").as<float>(PropKind::Float), -89015.0f);
                CHECK_EQ(location.field("Z").as<float>(PropKind::Float) +
                         offset.field("Z").as<float>(PropKind::Float), -131430.0f);
            }
            const auto pieces = property(actor, "FinalPieces");
            for (int j = 0; j < pieces.array().num; ++j)
                CHECK(!pieces.element(j).field("Emitter").object());
        }
        CHECK(programs(system)[1].completion == Completion::LifetimeScalar);
    }

    const auto* break_last = linker.find("AliceGame.GameBreakableActor.BreakLastApart");
    CHECK(break_last && break_last->kind == ObjKind::Function);
    if (break_last && break_last->kind == ObjKind::Function) {
        const auto script = disassemble(linker, static_cast<const Struct*>(break_last));
        const auto lighting = script.find("SetParticlesLighting");
        CHECK(lighting != std::string::npos);
        CHECK(script.find("SetTemplate", lighting) != std::string::npos);
    }

    std::set<int> removed;
    for (int prefab_id : {1534, 1535}) {
        const auto* prefab = linker.resolve(npcs, prefab_id);
        CHECK(prefab);
        const auto active = property(prefab, "PrefabArchetypes");
        const auto exclusions = property(prefab, "RemovedArchetypes");
        for (int id : {354, 355, 356, 357}) {
            const auto* candidate = linker.resolve(npcs, id);
            CHECK(candidate);
            for (int j = 0; j < active.array().num; ++j)
                CHECK(active.element(j).object() != candidate);
            for (int j = 0; j < exclusions.array().num; ++j)
                if (exclusions.element(j).object() == candidate) removed.insert(id);
        }
    }
    CHECK(removed == std::set<int>({354, 355, 356, 357}));
}

// The roof steam of Mirror's Edge: many effects throw one mesh, and each names another material for it.
TEST(particle_me_mesh_wears_the_material_of_its_module) {
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string effects = plain ? (std::filesystem::path(plain).parent_path() / "game/TdGame/CookedPC/Effects/FX_LevelEffects.upk").string() : "";
    if (!plain || !std::ifstream(effects)) {
        amrtest::skip("set ME_CAMPAIGN_PLAIN to the expanded packages, with the game folder next to it");
        return;
    }
    Linker linker;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}) {
        auto package = load(plain, name);
        if (!package) return;
        linker.add_package(std::move(package));
    }
    std::string error;
    auto package = Package::load_file(effects, Package::Mode::kWhole, &error);
    CHECK(package);
    if (!package) return;
    const Package* const smoke = package.get();
    linker.add_package(std::move(package));
    linker.link();
    CHECK(instantiate_all(linker, nullptr));
    // The mesh names one material for all of them, the module of each effect its own.
    const std::map<std::string, std::string> wears = {
        {"PS_FX_LevelFX_Smoke_ACSmokeDistance_07_SmallWisp", "M_FX_LevelFX_Smoke_ACSmokeDistance_07_Wisp"},
        {"PS_FX_LevelFX_Smoke_ACSmokeDistance_11_MediumBacklit", "M_FX_LevelFX_Smoke_ACSmokeDistance_11_Backlit"},
        {"PS_FX_LevelFX_Smoke_ACSmokeDistance_15_FarAwayBig", "M_FX_LevelFX_Smoke_ACSmokeDistance_15_FarAway"}};
    const auto name = [](const Object* o) { const std::string path = o ? o->path() : "none"; return path.substr(path.rfind('.') + 1); };
    size_t found = 0;
    for (const Object* o : linker.objects()) {
        if (!o || o->package != smoke || type_name(o) != "ParticleSystem") continue;
        const auto want = wears.find(name(o));
        if (want == wears.end()) continue;
        ++found;
        size_t meshes = 0;
        const auto emitters = property(o, "Emitters");
        for (int e = 0; e < emitters.array().num; ++e) {
            const auto levels = property(emitters.element(e).object(), "LODLevels");
            for (int n = 0; n < levels.array().num; ++n) {
                const Object* level = levels.element(n).object();
                const Object* type = property(level, "TypeDataModule").object();
                if (!type || !property(type, "Mesh").object()) continue;
                ++meshes;
                const std::string worn = name(mesh_material(level, type, 0, nullptr));
                if (worn != want->second) std::fprintf(stderr, "%s wears %s\n", want->first.c_str(), worn.c_str());
                CHECK(worn == want->second);
            }
        }
        CHECK(meshes > 0);
    }
    CHECK_EQ(found, wears.size());
}
