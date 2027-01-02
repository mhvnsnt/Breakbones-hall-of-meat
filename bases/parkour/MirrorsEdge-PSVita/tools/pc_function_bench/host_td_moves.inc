// The ticks of the moves (cases_moves.py). Part of host_moves.cpp, to reach the local functions of me_parkour.cpp.
namespace {
uint32_t word(const void* at, PropKind kind) {
    uint32_t v = 0;
    std::memcpy(&v, at, kind == PropKind::Byte ? 1 : 4);
    return v;
}

// Answers the questions of a move with the rows of the case, and keeps them.
struct MoveWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit MoveWorld(Bench& bench) : b(bench) {}
    void keep(const std::string& key, const Vec3& v) {
        const float at[]{v.x, v.y, v.z};
        for (int k = 0; k < 3; ++k) b.number(key + "+" + std::to_string(4 * k)) = at[k];
    }
    // The answer depends on the question alone. The same rule is `oracle` in cases_moves.py.
    bool foretell(const Vec3& start, const Vec3& end, const Vec3& extent, uint32_t flags, SweepHit* hit, const LineTraceQuery* query) {
        uint32_t h = b.loose("oracle");
        const auto mix = [&](uint32_t v) { h = (h ^ (v == 0x80000000u ? 0 : (v & 0x7FFFFFFFu) > 0x7F800000u ? 0x7FC00000u : v)) * 0x01000193u + 0x9E3779B9u; h ^= h >> 15; };
        const auto draw = [&] { h = h * 0x0019660Du + 0x3C6EF35Fu; return h >> 16; };
        for (const Vec3* at : {&start, &end, &extent})
            for (float v : {at->x, at->y, at->z}) mix(word(&v, PropKind::Float));
        mix(flags);
        const bool mesh = h >> 7 & 1;
        const bool odd = b.loose("oracle.odd") != 0;
        if (draw() % 8 >= b.loose("oracle.often") || (!odd && start.x == end.x && start.y == end.y && start.z < end.z)) return false;
        double t = draw() % 64 / 64.;
        if (draw() % 4 || !odd) t = b.loose("oracle.time") / 64.;
        const uint32_t kind = odd ? draw() % 8 : 0;
        if (!odd && (start.x != end.x || start.y != end.y)) {
            const Vec3 wall = vector(b, "oracle.wall");
            const double gone = double(wall.x) * (double(end.x) - start.x) + double(wall.y) * (double(end.y) - start.y);
            t = gone < 0. ? (double(b.number("oracle.place")) - (double(wall.x) * start.x + double(wall.y) * start.y)) / gone : -1.;
            if (!(t >= 0. && t <= 1.)) return false;
        }
        float other[3];
        for (float& v : other) v = float(draw() % 257 / 128. - 1.);
        if (!hit) return true;
        *hit = {};
        const auto at = [&](float x, float y) { return float(double(x) + (double(y) - double(x)) * t); };
        hit->time = float(t);
        hit->location = {at(start.x, end.x), at(start.y, end.y), at(start.z, end.z)};
        hit->normal = kind == 7 ? Vec3{other[0], other[1], other[2]} : start.x == end.x && start.y == end.y ? Vec3{0, 0, 1} : vector(b, "oracle.wall");
        auto& n = hit->normal;
        const double x = double(end.x) - start.x, y = double(end.y) - start.y, length = std::sqrt(x * x + y * y);
        if (kind > 2 && kind < 7 && length > 0.) n = {float(-x / length), float(-y / length), 0.f};
        if (double(n.x) * (double(end.x) - start.x) + double(n.y) * (double(end.y) - start.y) + double(n.z) * (double(end.z) - start.z) > 0.) n = {-n.x, -n.y, -n.z};
        const uint32_t time = word(&hit->time, PropKind::Float) | mesh;  // a time that is odd by itself is one of a mesh too
        std::memcpy(&hit->time, &time, sizeof time);
        pcbench::bare_contact(*hit, extent, query);
        return true;
    }
    bool ask(const std::string& kind, const Vec3& start, const Vec3& end, const Vec3& extent, uint32_t flags, SweepHit* hit,
             const LineTraceQuery* query) {
        if (b.loose("oracle.often")) return foretell(start, end, extent, flags, hit, query);
        const auto n = kind + std::to_string(++b.loose(kind + "s"));
        keep(n + ".start", start);
        keep(n + ".end", end);
        keep(n + ".extent", extent);
        b.loose(n + ".flags") = flags;
        if (!b.loose(n + ".hit")) return false;
        if (hit) {
            *hit = {};
            hit->time = b.number(n + ".time");
            hit->location = vector(b, n + ".location");
            hit->normal = vector(b, n + ".normal");
            pcbench::bare_contact(*hit, extent, query);
            for (const auto& [label, object] : b.objects) if (label == n + "_actor") hit->actor = object;
            if (b.objects.count("victim")) hit->actor = b.object(b.loose("struck") ? "victim" : "floor");
            const auto surface = [&](const char* what) {  // the choices of `on_surface` in cases_moves.py
                const auto which = b.loose(std::string("surface.") + what);
                return which ? b.object(which == 1 ? what : std::string(what) + std::to_string(which)) : nullptr;
            };
            hit->material_interface = surface("material");
            hit->producer_phys_material = surface("touch");
            if (auto* actor = surface("actor")) hit->actor = actor;
            hit->component = surface("mesh");
        }
        return true;
    }
    bool sweep_cylinder(const Vec3& start, const Vec3& end, float r, float h, SweepHit* hit, const Vec3*, const LineTraceQuery*) override {
        return ask("sweep", start, end, {r, r, h}, 0, hit, nullptr);
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool,
                    SweepContact, const LineTraceQuery* query) override {
        const auto* policy = query ? static_cast<const ActorLineTrace*>(query->context) : nullptr;
        if (query && query->hits && b.objects.count("thing0"))  // the chain of `on_the_way` in cases_moves.py
            for (int n = 0; n < 3; ++n) {
                const std::string key = "answer" + std::to_string(n);
                if (!b.loose(key + ".hit")) continue;
                SweepHit h;
                h.hit = true;
                h.time = float(n);
                h.location = vector(b, key + ".location");
                h.normal = vector(b, key + ".normal");
                h.actor = b.object("thing" + std::to_string(n));
                query->hits->push_back(h);
            }
        return ask("trace", start, end, extent, policy ? policy->flags : 0, hit, query);
    }
    bool point_check(const Vec3& at, const Vec3& extent, SweepHit*, bool, const CollisionActorFilter*) const override {
        auto* self = const_cast<MoveWorld*>(this);
        self->keep("point.at", at);
        self->keep("point.extent", extent);
        return b.loose("point.hit") != 0;
    }
    const CollisionStats& stats() const override { return none; }
};

// Which object of the case, in the order of their names.
uint32_t number(Bench& b, const void* at) {
    Object* given = nullptr;
    std::memcpy(&given, at, sizeof given);
    uint32_t n = 0;
    for (const auto& [label, object] : b.objects) if (++n; object == given) return n;
    return given ? 0xFFFFFFFFu : 0;
}

// Keeps the arguments of the script functions, and gives the answers of the case.
void answer(Bench& b, Object* object, const char* name, const Bench::Write& write, const Bench::Read& read) {
    auto* fn = b.world.linker().find_function(object->cls, names().make(name));
    if (!fn) throw std::runtime_error(std::string("no script function ") + name);
    std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
    if (write) write(fn, parms.data());
    for (const Property* p : fn->own_props) {
        if (!(p->prop_flags & CPF_Parm) || p->prop_flags & CPF_ReturnParm) continue;
        const auto* at = parms.data() + p->offset;
        b.loose(std::string("event.") + name + "." + names().str(p->name)) = p->pk == PropKind::Bool ? bool_get(p, at) : p->pk == PropKind::Object ? number(b, at) : word(at, p->pk);
    }
    if (auto* p = fn->return_prop; p && read) {
        const uint32_t v = b.loose(std::string("answer.") + name);
        if (p->pk == PropKind::Bool) bool_set(p, parms.data() + p->offset, v);
        else std::memcpy(parms.data() + p->offset, &v, std::min<size_t>(4, size_t(p->size())));
    }
    if (read) read(fn, parms.data());
}

// `call` runs in this world, for each row.
pcbench::Maker in_world(std::function<void(Bench&, Object* move, Object* pawn)> call) {
    return [call](Bench& b) {
        static std::unique_ptr<MoveWorld> world;
        world = std::make_unique<MoveWorld>(b);
        set_collision_world(world.get());
        b.answer = [&b](Object* object, const char* name, const Bench::Write& w, const Bench::Read& r) { answer(b, object, name, w, r); };
        auto *move = b.object("self"), *pawn = b.object("pawn");
        return [&b, call, move, pawn] {
            b.loose("traces") = b.loose("sweeps") = 0;
            call(b, move, pawn);
        };
    };
}
// A native that asks the world, called the way a script calls it. It takes no arguments.
pcbench::Maker native_in_world(const char* name) {
    return in_world([name](Bench& b, Object* move, Object*) {
        auto* fn = b.world.linker().find_function(move->cls, names().make(name));
        if (!fn) throw std::runtime_error(std::string("no script function ") + name);
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        b.vm.call(move, fn, parms.data(), true);
        if (auto* p = fn->return_prop; p && p->size() == 12) for (int k = 0; k < 12; k += 4) std::memcpy(&b.loose("ret+" + std::to_string(k)), parms.data() + p->offset + k, 4);
        else if (p) b.loose("ret") = p->pk == PropKind::Bool ? bool_get(p, parms.data() + p->offset) : word(parms.data() + p->offset, p->pk);
    });
}
// check_auto_moves: each move that is asked gives its own answer.
const pcbench::Register auto_moves("auto_moves", [](Bench& b) {
    auto run = in_world([](Bench& b, Object* move, Object* pawn) { check_auto_moves(b.world, pawn, move); })(b);
    const auto usual = b.answer;
    b.answer = [&b, usual](Object* object, const char* name, const Bench::Write& w, const Bench::Read& r) {
        if (!std::strcmp(name, "OnCanDoMove"))
            for (const auto& [label, known] : b.objects)
                if (known == object) {
                    ++b.loose("event.asks." + label);
                    b.loose("answer.OnCanDoMove") = b.loose("can." + label);
                }
        usual(object, name, w, r);
    };
    return run;
});
const pcbench::Register double_jump("native_in_world:CheckDoubleJump", native_in_world("CheckDoubleJump"));
const pcbench::Register hand_plant("native_in_world:DetectPossibleHandPlant", native_in_world("DetectPossibleHandPlant"));
// FindWallSide and FindWallForward: a side goes in, the place of the wall comes out.
pcbench::Maker wall_search(const char* name) {
    return in_world([name](Bench& b, Object* move, Object*) {
        auto* fn = b.world.linker().find_function(move->cls, names().make(name));
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        const Property* info = nullptr;
        for (const Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || p->prop_flags & CPF_ReturnParm) continue;
            if (p->pk == PropKind::Struct) info = p;
            else parms[size_t(p->offset)] = uint8_t(b.loose("side"));
        }
        auto* type = prop_struct_type(info);
        const auto field = [&](const char* name) { return type->find_prop(names().make(name)); };
        const auto each = [&](const std::function<void(uint32_t&, uint8_t*)>& pass) {
            const char* fields[]{"LedgeLocation", "LedgeNormal", "MoveNormal"};
            for (int n = 0; n < 3; ++n)
                for (int k = 0; k < 3; ++k) pass(b.loose("info+" + std::to_string(12 * n + 4 * k)), parms.data() + info->offset + field(fields[n])->offset + 4 * k);
        };
        each([](uint32_t& given, uint8_t* at) { std::memcpy(at, &given, 4); });
        b.vm.call(move, fn, parms.data(), true);
        each([](uint32_t& got, uint8_t* at) { std::memcpy(&got, at, 4); });
        const auto* feet = field("FeetExcluded");
        const auto* hands = field("HandsExcluded");
        b.loose("info+40") = bool_get(feet, parms.data() + info->offset + feet->offset) | bool_get(hands, parms.data() + info->offset + hands->offset) << 1;
        b.loose("ret") = parms[size_t(fn->return_prop->offset)];
    });
}
const pcbench::Register wall_side("wall_side", wall_search("FindWallSide"));
const pcbench::Register wall_forward("wall_forward", wall_search("FindWallForward"));
const pcbench::Register soft("soft_landing", native_in_world("IsLandingOnSoftObject"));
const pcbench::Register soft_fall("soft_fall", in_world([](Bench& b, Object*, Object* pawn) {
    Vec3 place;
    b.loose("ret") = soft_landing_trace(b.world, pawn, place);
    if (b.loose("ret"))
        for (int k = 0; k < 3; ++k) b.number("place+" + std::to_string(4 * k)) = (&place.x)[k];
}));
const pcbench::Register vault_place("native_in_world:GetPreciseLocation", native_in_world("GetPreciseLocation"));
const pcbench::Register legs("leg_placement", in_world([](Bench& b, Object* move, Object*) { b.loose("ret") = wall_leg_placement(b.world, move); }));
const pcbench::Register uncrouch("can_uncrouch", native_in_world("TestCanUnCrouch"));
const pcbench::Register pre("pre_move", in_world([](Bench& b, Object* move, Object* pawn) { pre_physics_move(b.world, pawn, move, b.number("dt")); }));
const pcbench::Register post("post_move", in_world([](Bench& b, Object* move, Object* pawn) { post_physics_move(b.world, pawn, move, b.number("dt")); }));
const pcbench::Register may_climb("can_wall_climb", in_world([](Bench& b, Object* move, Object*) { b.loose("ret") = can_wall_climb(b.world, move); }));
const pcbench::Register may_grab("can_reach_grab", in_world([](Bench& b, Object* move, Object*) { b.loose("ret") = can_reach_grab(b.world, move); }));
const pcbench::Register to_ledge("adjust_grab", in_world([](Bench& b, Object* move, Object* pawn) { adjust_grab(b.world, pawn, move); }));
const pcbench::Register coil("coil", in_world([](Bench& b, Object* move, Object* pawn) {
    pre_physics_move(b.world, pawn, move, b.number("dt"));
    me_advance_coil(b.world, pawn, move, b.number("dt"));
}));
const pcbench::Register climb("climb_tick", in_world([](Bench& b, Object* move, Object* pawn) { me_tick_climb(b.world, pawn, move, b.number("dt")); }));
const pcbench::Register slide_flight("climb_flight", in_world([](Bench& b, Object* move, Object* pawn) { me_fly(b.world, pawn, b.number("dt")); }));
const pcbench::Register precise_flight("precise_flight", in_world([](Bench& b, Object* move, Object* pawn) { me_fly(b.world, pawn, b.number("dt")); }));
const pcbench::Register zip_flight("zipline_flight", in_world([](Bench& b, Object*, Object* pawn) {
    me_fly(b.world, pawn, b.number("dt"));
}));
const pcbench::Register landing_place("native_in_world:GetPreciseLandingLocation", native_in_world("GetPreciseLandingLocation"));
const pcbench::Register bot_tick("bot_tick", in_world([](Bench& b, Object*, Object* pawn) { me_tick_bot_move(b.world, pawn, b.number("dt")); }));
const pcbench::Register to_pipe("transfer_to_ladder", in_world([](Bench& b, Object* move, Object* pawn) {
    std::vector<MeLadderBrush> brushes;
    for (const char* name : {"pipe0", "pipe1", "pipe2"}) brushes.push_back({b.object(name), nullptr});
    Vec3 out[3]{vector(b, "out0"), vector(b, "out1"), vector(b, "out2")};
    b.loose("ret") = me_transfer_to_ladder(b.world, pawn, move, b.world.get_byte(move, "TransferHint"), brushes,
        [&](const MeLadderBrush& at, const Vec3& start, const Vec3& end, const Vec3& extent, float& time) {
            for (int n = 0; n < 3; ++n) {
                if (brushes[size_t(n)].volume != at.volume) continue;
                const std::string key = "answer" + std::to_string(n);
                if (n == 0 || !b.loose("traces")) {
                    auto& world = static_cast<MoveWorld&>(*collision_world());
                    world.keep("trace1.start", start), world.keep("trace1.end", end), world.keep("trace1.extent", extent);
                }
                b.loose("traces") = 1;
                time = b.number(key + ".time");
                return b.loose(key + ".hit") != 0;
            }
            return false;
        }, out);
    for (int n = 0; n < 3; ++n) static_cast<MoveWorld&>(*collision_world()).keep("out" + std::to_string(n), out[n]);
}));
const pcbench::Register barge_list("barge_targets", in_world([](Bench& b, Object* move, Object*) {
    auto* fn = b.world.linker().find_function(move->cls, names().make("FindAdditionalTargets"));
    std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
    const Property* list = nullptr;
    int place = 0;
    for (const Property* p : fn->own_props) {
        if (!(p->prop_flags & CPF_Parm)) continue;
        auto* at = parms.data() + p->offset;
        if (p->pk == PropKind::Array) list = p;
        else if (p->pk == PropKind::Struct) { const Vec3 v = vector(b, place++ ? "end" : "start"); std::memcpy(at, &v, sizeof v); }
        else { auto* besides = b.loose("besides") ? b.object("thing1") : nullptr; std::memcpy(at, &besides, sizeof besides); }
    }
    b.vm.call(move, fn, parms.data(), true);
    ScriptArray found;
    std::memcpy(&found, parms.data() + list->offset, sizeof found);
    b.loose("list+4") = uint32_t(found.num);
    auto* type = prop_struct_type(prop_inner(list));
    for (int n = 0; n < found.num && n < 3; ++n) {
        const auto* row = static_cast<const uint8_t*>(found.data) + size_t(n) * prop_element_stride(prop_inner(list));
        const std::string key = "rows+";
        Object* actor = nullptr;
        std::memcpy(&actor, row + type->find_prop(names().make("BargeActor"))->offset, sizeof actor);
        uint32_t number = 0;
        for (const auto& [label, object] : b.objects) if (++number; object == actor) b.loose(key + std::to_string(32 * n)) = number;
        std::memcpy(&actor, row + type->find_prop(names().make("HitPhysMaterial"))->offset, sizeof actor);
        b.loose(key + std::to_string(32 * n + 28)) = actor != nullptr;
        for (int k = 0; k < 3; ++k) {
            std::memcpy(&b.loose(key + std::to_string(32 * n + 4 + 4 * k)), row + type->find_prop(names().make("HitNormal"))->offset + 4 * k, 4);
            std::memcpy(&b.loose(key + std::to_string(32 * n + 16 + 4 * k)), row + type->find_prop(names().make("HitLocation"))->offset + 4 * k, 4);
        }
    }
}));

// The bar. Whether it holds a point is the answer of the case.
std::function<bool(const Vec3&)> bar_holds;
pcbench::Maker on_a_bar(std::function<void(Bench&, Object* move, Object* pawn)> call) {
    return in_world([call](Bench& b, Object* move, Object* pawn) {
        bar_holds = [&b](const Vec3& at) {
            static_cast<MoveWorld&>(*collision_world()).keep("point", at);
            return b.loose("holds") != 0;
        };
        me_swing_holds = [](World&, Object*, Vec3 at) { return bar_holds(at); };
        call(b, move, pawn);
    });
}
const pcbench::Register shimmy("swing_shimmy", on_a_bar([](Bench& b, Object* move, Object*) { me_swing_shimmy(b.world, move, b.number("dt")); }));
const pcbench::Register swing_tick("swing_tick", on_a_bar([](Bench& b, Object* move, Object* pawn) { me_advance_swing(b.world, pawn, actor_shape(b.world, pawn), move, b.number("dt")); }));
const pcbench::Register swing_after("swing_after", on_a_bar([](Bench& b, Object* move, Object* pawn) { post_physics_move(b.world, pawn, move, b.number("dt")); }));
// The natives of a bar, with one number or one place.
pcbench::Maker bar_native(const char* name) {
    return on_a_bar([name](Bench& b, Object* move, Object*) {
        auto* fn = b.world.linker().find_function(move->cls, names().make(name));
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        for (const Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || p->prop_flags & CPF_ReturnParm) continue;
            if (p->pk == PropKind::Struct) { const Vec3 v = vector(b, "place"); std::memcpy(parms.data() + p->offset, &v, sizeof v); }
            else std::memcpy(parms.data() + p->offset, &b.number("number"), 4);
        }
        b.vm.call(move, fn, parms.data(), true);
        const auto* out = parms.data() + fn->return_prop->offset;
        if (fn->return_prop->pk == PropKind::Struct) for (int k = 0; k < 3; ++k) std::memcpy(&b.loose("out+" + std::to_string(4 * k)), out + 4 * k, 4);
        else b.loose("ret") = fn->return_prop->pk == PropKind::Bool ? bool_get(fn->return_prop, out) : word(out, fn->return_prop->pk);
    });
}
const pcbench::Register bar_point("bar:CanShimmy", bar_native("CanShimmy"));
const pcbench::Register bar_place("bar:GetPawnLocation", bar_native("GetPawnLocation"));
const pcbench::Register bar_angle("bar:GetPawnAngle", bar_native("GetPawnAngle"));
const pcbench::Register bar_next("swing_target", in_world([](Bench& b, Object* move, Object*) {
    uint32_t asked = 0;
    auto& world = static_cast<MoveWorld&>(*collision_world());
    auto* target = me_swing_target(b.world, move, [&](const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit& hit) {
        const auto n = asked++;  // the volumes of `on_the_line` in cases_moves.py
        if (n < 2 || n == 10) {
            const auto key = "trace" + std::to_string(n + 1);
            world.keep(key + ".start", start), world.keep(key + ".end", end), world.keep(key + ".extent", extent);
        }
        const auto which = b.loose(n < 2 ? "way" + std::to_string(n) : "way2");
        if (!which) return false;
        hit.actor = b.object(which == 1 ? "volume" : which == 2 ? "other" : "ladder");
        hit.location = vector(b, "place");
        return true;
    });
    b.loose("traces") = asked;
    b.loose("ret") = number(b, &target);
}));
// The moves along the curve of a volume.
const pcbench::Register balance("balance_tick", in_world([](Bench& b, Object* move, Object* pawn) { update_balance(b.world, pawn, move, b.number("dt")); }));
const pcbench::Register ledge_walk("ledge_walk_tick", in_world([](Bench& b, Object* move, Object* pawn) { advance_ledgewalk(b.world, pawn, move, b.object("volume"), b.number("dt")); }));
const pcbench::Register zip("zip_line_tick", in_world([](Bench& b, Object* move, Object* pawn) { me_tick_zipline(b.world, pawn, move, b.number("dt")); }));
}  // namespace

// A scene gives the weights of one row to the slots that have its name.
const pcbench::Register scene_weights("scene_weights", [](Bench& b) {
    return [&b] {
        float channels[3];
        for (int k = 0; k < 3; ++k) std::memcpy(&channels[k], &b.loose("channels+" + std::to_string(4 * k)), 4);
        const uint32_t name[] = {b.loose("rows+0"), b.loose("rows+4")};
        for (const char* label : {"slot1", "slot2"}) {
            auto* slot = b.object(label);
            if (std::memcmp(slot->props + b.world.prop_of(slot, "NodeName")->offset, name, sizeof name)) continue;
            const auto children = apt::property(slot, "Children");
            std::vector<float> weights(size_t(children.array().num));
            me_scene_weights(channels, 3, weights.data(), int(weights.size()));
            for (size_t i = 0; i < weights.size(); ++i) {
                const auto weight = children.element(int(i)).field("Weight");
                std::memcpy(const_cast<uint8_t*>(weight.data), &weights[i], 4);
            }
        }
    };
});
