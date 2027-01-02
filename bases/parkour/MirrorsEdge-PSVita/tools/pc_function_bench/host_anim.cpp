// The nodes of the animation trees. The file is included, not linked, to reach its local functions.
#include "core/animtree.cpp"

#include "core/audio_runtime.h"
#include "core/me_parkour.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
// A tree of one node, with the fields that AnimTreeRuntime binds for the owner of a tree.
struct OneNode {
    Bench& b;
    AnimTreeRuntime::Impl im;
    AnimTreeRuntime::Impl::TickProps fields;

    explicit OneNode(Bench& bench) : b(bench), fields(bench.object("self")) {
        auto* node = b.object("self");
        im.world = &b.world;
        im.owner = b.object("pawn");
        im.nodes = {node};
        const auto* given = read_array(node, fields.children);
        const int children = given ? given->num : 0;
        im.children.resize(1);
        im.children[0].resize(size_t(children));
        im.selector_kinds = {selector_kind_of(node)};
        im.node_props.resize(1);
        im.node_props[0].tick = &fields;
        im.blends.resize(1);
        im.has_blend = {1};
        im.blends[0].reset(children, 0);
        im.owner_moves = prop(im.owner, "Moves");
        im.owner_weapon = prop(im.owner, "MyWeapon");
        im.owner_controller = prop(im.owner, "myController");
        im.pawn_controller = prop(im.owner, "Controller");
        im.owner_anim_controller = prop(im.owner, "myAnimationController");
        im.owner_forward = prop(im.owner, "bGoingForward");
        im.old_movement = prop(im.owner, "OldMovementState");
        im.walking_state = prop(im.owner, "CurrentWalkingState");
        im.weapon_state = prop(im.owner, "WeaponAnimState");
        im.against_wall = prop(im.owner, "AgainstWallState");
        im.dying_from_cover = prop(im.owner, "bDyingFromCover");
        im.player_controller = b.world.linker().find_class("Engine.PlayerController");
        im.cinematic_mode = im.player_controller->find_prop(names().make("bCinematicMode"));
        im.actor_rotation = prop(im.owner, "Rotation");
        im.remote_view_yaw = prop(im.owner, "RemoteViewYaw");
        im.ladder_type = prop(im.owner, "LadderType");
        im.climb_down_fast = prop(im.owner, "bClimbDownFast");
        im.climb_left_hand = prop(im.owner, "bClimbLeftHand");
    }
    // What update_owner_state reads of the pawn before the nodes of a tick.
    void read_owner() {
        im.td_player = true;
        im.component = im.owner;
        update_owner_state(&im);
    }
};

// The child that a node chooses. The PC calls the function of the class for it, ours has one function for all of them.
// `child` is for the nodes that say nothing when they have no opinion, `ret` for those that always answer.
const pcbench::Register child("child", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    return [&b, tree] {
        tree->read_owner();
        const int chosen = td_child(&tree->im, 0);
        b.loose("ret") = uint32_t(chosen);
        if (chosen >= 0) b.loose("child") = uint32_t(chosen);
    };
});

// One tick of a node that has weight, by the same walk that ticks a tree. What the PC keeps in the node, ours keeps in the
// blend beside it. The node had weight before unless `came` is given.
const pcbench::Register tick("tick_node", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    im.kinds = {Kind::BlendList};
    im.child_indices.resize(1);
    im.child_indices[0].assign(im.children[0].size(), -1);
    im.root_index = 0;
    im.tick_order = {{b.object("self"), &tree->fields, 0}};
    im.tick_place = {0};
    im.node_just_became_relevant = {0};
    im.node_tick_tag = {0};
    im.weight_acc = im.tick_weights = {0.f};
    im.visit_all();
    auto* mesh = b.object("mesh");
    im.tick_tag = prop(mesh, "TickTag");
    im.pause_anims = prop(mesh, "bPauseAnims");
    return [&b, tree, mesh] {
        auto& im = tree->im;
        auto* node = b.object("self");
        const auto& f = tree->fields;
        auto& blend = im.blends[0];
        blend.reset(blend.child_count, 0);
        blend.target = read_int(node, f.active_child);
        blend.blend_left = blend.blend_time = read_float(node, f.blend_left);
        const auto* children = read_array(node, f.children);
        const int stride = prop_element_stride(prop_inner(f.children));
        for (int c = 0; c < blend.child_count; ++c)
            std::memcpy(&blend.weight[size_t(c)], static_cast<uint8_t*>(children->data) + c * stride + f.child_weight->offset, 4);
        im.node_relevant = {1};
        tree->read_owner();
        im.component = mesh;
        im.tick_dt = b.number("dt");
        core_natives_seed(b.loose("seed"));
        // The walk writes these on the PC too, around the function that is compared.
        const float weight = read_float(node, f.weight);
        const int tag = read_int(node, f.tag), tick = read_int(mesh, im.tick_tag);
        me_tick_anim_nodes(&im, b.number("dt"));
        write_float(node, f.weight, weight);
        write_int(node, f.tag, tag);
        write_int(mesh, im.tick_tag, tick);
        if (im.selector_kinds[0] == SelectorKind::TdCustomBlend) return;  // it keeps all of it in the node
        me_sync_blend_targets(node, blend, f.targets);
        sync_td_slot_weights(node, blend, &f);  // ours writes the node only while a blend runs
    };
});

// The share of the second child of an AnimNodeBlend: the order of a script or of the crowd, and one tick.
const pcbench::Register share_order("share_order", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    return [&b, tree] { set_blend_target(b.object("self"), tree->im.blends[0], tree->fields, b.number("target"), b.number("seconds")); };
});
const pcbench::Register share_tick("share_tick", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    return [&b, tree] {
        auto& blend = tree->im.blends[0];
        blend.weight = {NAN, NAN};  // the share is written on each side
        me_step_blend(b.object("self"), blend, b.number("dt"), tree->fields);
    };
});

// One tick of a node with two children and fixed weights: what each child gets.
const pcbench::Register crossfade("crossfade", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    auto* node = b.object("self");
    im.kinds = {kind_of(node), Kind::Other, Kind::Other};
    im.child_indices = {{1, 2}, {}, {}};
    im.blends.resize(3);
    im.has_blend = {1, 0, 0};
    im.nodes.resize(3);
    im.node_props.resize(3);
    if (im.kinds[0] == Kind::PerBone) im.node_props[0].child2_weight = prop(node, "Child2Weight");
    im.root_index = 0;
    im.tick_order = {{node, &tree->fields, 0}};
    im.tick_place = {0, 1, 2};
    im.node_relevant = {1, 0, 0};
    im.node_just_became_relevant = {0, 0, 0};
    im.node_tick_tag = {0, 0, 0};
    im.weight_acc = im.tick_weights = {0.f, 0.f, 0.f};
    im.visit_all();
    im.component = b.object("mesh");
    im.tick_tag = prop(im.component, "TickTag");
    im.pause_anims = prop(im.component, "bPauseAnims");
    return [&b, tree, node] {
        auto& im = tree->im;
        share_two(node, im.blends[0]);
        im.node_relevant[0] = 1;
        const int tag = read_int(node, tree->fields.tag), tick = read_int(im.component, im.tick_tag);  // of the walk around it
        me_tick_anim_nodes(&im, b.number("dt"));
        write_int(node, tree->fields.tag, tag);
        write_int(im.component, im.tick_tag, tick);
        const auto held = apt::property(node, "Children");
        for (int c = 0; c < 2; ++c) {
            const float share = im.blends[0].weight_of(c), given = im.weight_acc[size_t(c) + 1];
            auto* child = b.object(c ? "second" : "first");
            write_float(child, prop(child, "TotalWeightAccumulator"), given);
            std::memcpy(const_cast<uint8_t*>(held.element(c).field("Weight").data), &share, 4);
            std::memcpy(const_cast<uint8_t*>(held.element(c).field("TotalWeight").data), &given, 4);
        }
    };
});

// Celeste stands with her fists up. `state` is the state of her controller, `is_celeste` its class.
const pcbench::Register fists("fists", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    return [&b, tree] {
        auto* mind = b.object(b.loose("is_celeste") ? "ai" : "other");
        write_object(tree->im.owner, tree->im.pawn_controller, b.loose("mind") ? mind : nullptr);
        static const char* const states[] = {"", "TdGame.TdAi_Celeste.Taser", "TdGame.TdAIController.Immobile", "TdGame.TdAIController.Idle"};
        const uint32_t now = b.loose("state");
        const_cast<Vm&>(b.world.vm()).state_of(mind).state = now ? static_cast<State*>(b.world.linker().find(states[now])) : nullptr;
        tree->read_owner();
        // Child 0 is the state 1 of the PC, see UTdAnimNodeSwitch::GetActiveState.
        b.loose("ret") = uint32_t(td_child(&tree->im, 0));
        write_object(tree->im.owner, tree->im.pawn_controller, nullptr);
    };
});

// The pawn of a node that follows a state. `who`: nobody, the pawn (its own mesh, or a weapon on its socket), a loose weapon.
const pcbench::Register state_owner("state_owner", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto* mesh = b.object("mesh");
    tree->im.component = mesh;
    return [&b, tree, mesh] {
        const uint32_t who = b.loose("who");
        const bool socket = who == 1 && b.loose("on_socket");
        tree->im.owner = who == 0 ? nullptr : b.object(who == 1 && !socket ? "pawn" : "weapon");
        bind_weapon_tree(&tree->im);
        b.world.set_skeletal_attachment(mesh, socket ? b.object("body") : nullptr);
        b.loose("found") = state_pawn(&tree->im) == b.object("pawn");
        b.world.set_skeletal_attachment(mesh, nullptr);
    };
});

// The pawn of a clip: the owner of the mesh, or the one who holds the weapon that owns it.
const pcbench::Register clip_owner("clip_owner", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto* mesh = b.object("mesh");
    tree->im.component = mesh;
    tree->im.component_owner = prop(mesh, "Owner");
    tree->im.owner = nullptr;
    return [&b, tree, mesh] {
        const uint32_t who = b.loose("who");
        write_object(mesh, tree->im.component_owner, who == 0 ? nullptr : b.object(who == 1 ? "pawn" : "weapon"));
        auto* found = me_resolve_td_pawn_owner(&tree->im, b.object("self"), tree->fields);
        b.loose("found") = found ? 1 : 0;
        write_object(mesh, tree->im.component_owner, nullptr);
    };
});

// A tree of one sequence, "self", with the clip "clip".
std::shared_ptr<OneNode> one_sequence(Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    auto* node = b.object("self");
    auto* mesh = b.object("mesh");
    auto* clip = b.object("clip");
    im.component = mesh;
    im.component_owner = prop(mesh, "Owner");
    im.global_scale = prop(mesh, "GlobalAnimRateScale");
    im.use_raw = prop(mesh, "bUseRawData");
    im.force_refpose = prop(mesh, "ForceRefposeCount");
    im.owner_mesh = prop(im.owner, "Mesh");
    im.seq_states.resize(1);
    im.has_sequence = {1};
    im.tick_weights = {0.f};
    im.node_issuing_notifies = {0};
    im.node_sequences = {clip};
    im.sequence_entries.resize(1);
    im.node_props[0].anim_seq_name = prop(node, "AnimSeqName");
    im.node_sequence_name = {read_name(node, im.node_props[0].anim_seq_name)};
    im.node_props[0].clip = new AnimTreeRuntime::Impl::ClipProps(clip);
    return tree;
}

// One tick of a sequence that is in no synchronised group.
const pcbench::Register sequence("tick_sequence", [](Bench& b) {
    auto tree = one_sequence(b);
    auto* node = b.object("self");
    return [&b, tree, node] {
        auto& im = tree->im;
        im.node_relevant = {uint8_t(read_bool(node, tree->fields.relevant))};
        im.tick_weights[0] = read_float(node, tree->fields.weight);
        me_tick_sequence(&im, 0, b.number("dt"), b.number("weight"));
    };
});

const pcbench::Register clip_place("clip_place", [](Bench& b) {
    auto tree = one_sequence(b);
    return [&b, tree] {
        tree->im.tick_weights[0] = read_float(b.object("self"), tree->fields.weight);
        me_set_position(&tree->im, 0, tree->im.seq_states[0], b.number("time"), b.loose("fire"));
    };
});

const pcbench::Register clip_time("clip_time", [](Bench& b) {
    auto tree = one_sequence(b);
    return [&b, tree] { b.number("ret") = me_playback_length(&tree->im, 0); };
});
const pcbench::Register clip_part("clip_part", [](Bench& b) {
    auto tree = one_sequence(b);
    return [&b, tree] { b.number("ret") = me_normalized_position(&tree->im, 0); };
});

// One tick of a node that keeps the clips of a group in step: three clips, all with weight.
const pcbench::Register synch("tick_synch", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    auto* node = b.object("self");
    auto* mesh = b.object("mesh");
    im.component = mesh;
    im.component_owner = prop(mesh, "Owner");
    im.global_scale = prop(mesh, "GlobalAnimRateScale");
    im.use_raw = prop(mesh, "bUseRawData");
    im.force_refpose = prop(mesh, "ForceRefposeCount");
    im.owner_mesh = prop(im.owner, "Mesh");
    im.kinds = {Kind::Synch, Kind::Sequence, Kind::Sequence, Kind::Sequence};
    im.child_indices.resize(4);
    im.node_props.resize(4);
    im.node_sequences.resize(4);
    im.node_sequence_name.resize(4);
    im.sequence_entries.resize(4);
    for (int n = 0; n < 3; ++n) {
        auto* seq = b.object("seq" + std::to_string(n));
        auto& at = im.node_props[size_t(n) + 1];
        im.nodes.push_back(seq);
        at.tick = new AnimTreeRuntime::Impl::TickProps(seq);
        at.clip = new AnimTreeRuntime::Impl::ClipProps(b.object("clip" + std::to_string(n)));
        at.anim_seq_name = prop(seq, "AnimSeqName");
        im.node_indices[seq] = n + 1;
        im.node_sequences[size_t(n) + 1] = b.object("clip" + std::to_string(n));
        im.node_sequence_name[size_t(n) + 1] = read_name(seq, at.anim_seq_name);
    }
    im.has_sequence = {0, 1, 1, 1};
    im.seq_states.resize(4);
    im.node_relevant = {1, 1, 1, 1};
    im.node_issuing_notifies = {0, 0, 0, 0};
    im.weight_acc = im.tick_weights = {0.f, 0.f, 0.f, 0.f};
    bind_synch_node(&im, 0);
    return [&b, tree, node] {
        auto& im = tree->im;
        auto& synch = im.synch_nodes[0];
        auto& members = *reinterpret_cast<ScriptArray*>(static_cast<uint8_t*>(read_array(node, synch.groups)->data) + synch.seq_nodes->offset);
        array_resize(members, 3, int32_t(sizeof(Object*)));
        for (size_t n = 0; n < 3; ++n) {
            static_cast<Object**>(members.data)[n] = im.nodes[n + 1];
            im.tick_weights[n + 1] = read_float(im.nodes[n + 1], im.node_props[n + 1].tick->weight);
        }
        me_tick_synch_node(&im, 0, b.number("dt"), b.number("weight"));
        array_resize(members, 0, int32_t(sizeof(Object*)));
    };
});

// The movement of a clip on the mesh, its turn on the pawn and on his controller.
auto carried_by(bool guard) {
    return [guard](Bench& b) -> std::function<void()> {
    auto im = std::make_shared<AnimTreeRuntime::Impl>();
    im->world = &b.world;
    im->component = b.object("mesh");
    im->owner = b.object("pawn");
    im->td_bot = guard;
    im->td_player = !guard;
    im->mesh_to_comp = {0, 0, 0, 1};
    im->root_motion_delta = prop(im->component, "RootMotionDelta");
    im->root_motion_translation = prop_struct_type(im->root_motion_delta)->find_prop(names().make("Translation"));
    return [&b, im] {
        im->has_root_motion = b.loose("moves") != 0;
        im->root_motion = {b.number("motion+0"), b.number("motion+4"), b.number("motion+8")};
        im->playback_yaw = im->has_root_motion ? int32_t(b.loose("turn")) : 0;
        process_root_motion(im.get(), b.number("dt"));
        if (clips_turn(im.get())) turn_with_clip(im.get(), b.number("dt"));  // the condition of AnimTreeRuntime::tick
    };
    };
}
const pcbench::Register carries("clip_carries", carried_by(true));
const pcbench::Register carries_her("clip_carries_her", carried_by(false));

const pcbench::Register groups("group_tick", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    auto* node = b.object("self");
    auto* mesh = b.object("mesh");
    im.component = mesh;
    im.component_owner = prop(mesh, "Owner");
    im.global_scale = prop(mesh, "GlobalAnimRateScale");
    im.use_raw = prop(mesh, "bUseRawData");
    im.force_refpose = prop(mesh, "ForceRefposeCount");
    im.owner_mesh = prop(im.owner, "Mesh");
    im.kinds = {Kind::Other, Kind::Sequence, Kind::Sequence, Kind::Sequence};
    im.child_indices.resize(4);
    im.node_props.resize(4);
    im.node_sequences.resize(4);
    im.node_sequence_name.resize(4);
    im.sequence_entries.resize(4);
    for (int n = 0; n < 3; ++n) {
        auto* seq = b.object("seq" + std::to_string(n));
        auto& at = im.node_props[size_t(n) + 1];
        im.nodes.push_back(seq);
        at.tick = new AnimTreeRuntime::Impl::TickProps(seq);
        at.clip = new AnimTreeRuntime::Impl::ClipProps(b.object("clip" + std::to_string(n)));
        at.anim_seq_name = prop(seq, "AnimSeqName");
        im.node_indices[seq] = n + 1;
        im.node_sequences[size_t(n) + 1] = b.object("clip" + std::to_string(n));
        im.node_sequence_name[size_t(n) + 1] = read_name(seq, at.anim_seq_name);
    }
    im.has_sequence = {0, 1, 1, 1};
    im.seq_states.resize(4);
    im.node_relevant = {1, 1, 1, 1};
    im.node_issuing_notifies = {0, 0, 0, 0};
    im.weight_acc = im.tick_weights = {0.f, 0.f, 0.f, 0.f};
    im.tree_root = node;
    im.anim_groups = prop(node, "AnimGroups");
    const auto* row = prop_inner(im.anim_groups);
    const auto* type = prop_struct_type(row);
    im.group_name = type->find_prop(names().make("GroupName"));
    im.group_rate = type->find_prop(names().make("RateScale"));
    im.group_synch = type->find_prop(names().make("SynchMaster"));
    im.group_notify = type->find_prop(names().make("NotifyMaster"));
    im.group_stride = prop_element_stride(row);
    for (int i = 1; i < 4; ++i) im.sequence_ticks.push_back({im.nodes[i], im.node_props[i].tick, i});
    return [&b, tree] {
        auto& im = tree->im;
        for (size_t n = 1; n < 4; ++n) {
            im.tick_weights[n] = read_float(im.nodes[n], im.node_props[n].tick->weight);
            im.node_relevant[n] = b.world.get_bool(im.nodes[n], "bRelevant");
        }
        me_tick_anim_groups(&im, b.number("dt"));
    };
});

// One tick of a slot, with the clip of its second child.
const pcbench::Register slot("tick_slot", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    auto* node = b.object("self");
    auto* seq = b.object("seq");
    auto* mesh = b.object("mesh");
    auto fields = std::make_shared<AnimTreeRuntime::Impl::TickProps>(seq);
    im.component = mesh;
    im.nodes = {node, seq};
    im.kinds = {Kind::Slot, Kind::Sequence};
    im.selector_kinds = {selector_kind_of(node), selector_kind_of(seq)};
    im.child_indices = {{-1, 1}, {}};
    im.node_props.resize(2);
    im.node_props[1].tick = fields.get();
    im.node_props[1].clip = new AnimTreeRuntime::Impl::ClipProps(b.object("clip"));
    im.node_props[1].anim_seq_name = prop(seq, "AnimSeqName");
    im.node_sequence_name = {{}, read_name(seq, im.node_props[1].anim_seq_name)};
    im.has_sequence = {0, 1};
    im.blends.resize(2);
    im.has_blend = {1, 0};
    im.seq_states.resize(2);
    im.sequence_entries.resize(2);
    im.root_index = 0;
    im.tick_order = {{node, &tree->fields, 0}};
    im.tick_place = {0, 0};
    im.node_just_became_relevant = {0, 0};
    im.node_tick_tag = {0, 0};
    im.weight_acc = im.tick_weights = {0.f, 0.f};
    im.global_scale = prop(mesh, "GlobalAnimRateScale");
    im.tick_tag = prop(mesh, "TickTag");
    im.pause_anims = prop(mesh, "bPauseAnims");
    im.visit_all();
    return [&b, tree, fields, node, seq, mesh] {
        auto& im = tree->im;
        const auto& f = tree->fields;
        im.node_sequences = {nullptr, read_object(seq, prop(seq, "AnimSeq"))};
        auto& blend = im.blends[0];
        blend.reset(2, 0);
        blend.target = read_int(node, f.target_child);
        blend.blend_left = blend.blend_time = read_float(node, f.blend_left);
        const auto* children = read_array(node, f.children);
        const int stride = prop_element_stride(prop_inner(f.children));
        for (int c = 0; c < 2; ++c)
            std::memcpy(&blend.weight[size_t(c)], static_cast<uint8_t*>(children->data) + c * stride + f.child_weight->offset, 4);
        im.node_relevant = {1, 1};
        // The walk writes these on the PC too, around the function that is compared.
        const float weight = read_float(node, f.weight);
        const int tag = read_int(node, f.tag), tick = read_int(mesh, im.tick_tag);
        me_tick_anim_nodes(&im, b.number("dt"));
        write_float(node, f.weight, weight);
        write_int(node, f.tag, tag);
        write_int(mesh, im.tick_tag, tick);
    };
});

// The aim of an UAnimNodeAimOffset. Ours keeps it beside the node, here it goes back into the fields of the PC.
const pcbench::Register aim("tick_aim", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    return [&b, tree] {
        using Aim = AnimTreeRuntime::Impl::AimNode;
        auto& im = tree->im;
        auto* n = b.object("self");
        const auto source = class_is(n, "TdAnimNodeDirBone") ? Aim::Source::Legs
            : class_is(n, "TdAnimNodeLean") ? Aim::Source::Run
            : class_is(n, "TdAnimNodeLandOffset") ? Aim::Source::Land
            : get_bool(n, "bManualAim") ? Aim::Source::Script
            : get_bool(n, "bInterpolateHorizontalAiming") ? Aim::Source::Follow : Aim::Source::Angles;
        Aim one{0, source, get_bool(n, "bUsePitch"), get_bool(n, "bInvertXAxis")};
        one.profile = read_int(n, prop(n, "CurrentProfileIndex"));
        one.from_legs = get_bool(n, "bAimSourceIsLegRotation");
        one.speed = get_float(n, "HorizontalInterpolationSpeed");
        one.steepness = get_float(n, "InterpolatedCurveSteepness");
        one.value = source == Aim::Source::Land ? get_float(n, "LandTimer") : get_float(n, "InterpolationValue");
        one.landing = get_bool(n, "IsLanding");
        auto* at = reinterpret_cast<float*>(n->props + prop(n, "Aim")->offset);
        one.x = at[0], one.y = at[1];
        if (Property* wanted = prop(n, "WantedAiming")) std::memcpy(&one.wanted, n->props + wanted->offset, 4);
        im.aims = {one};
        im.node_relevant = {1};
        tick_aim(&im, 0, b.number("dt"));
        const auto& out = im.aims[0];
        if (Property* wanted = prop(n, "WantedAiming")) std::memcpy(n->props + wanted->offset, &out.wanted, 4);
        if (b.loose("only_wanted")) return;  // the PC moves the angle in another function
        at[0] = out.x, at[1] = out.y;
        write_float(n, prop(n, "InterpolatedCurveSteepness"), out.steepness);
        write_float(n, prop(n, "InterpolationValue"), out.value);
        write_float(n, prop(n, "LandTimer"), out.value);
        write_bool(n, prop(n, "IsLanding"), out.landing);
    };
});

const pcbench::Register scale("scale_play_rate", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    return [&b, tree] {
        auto* node = b.object("self");
        b.number("ret") = me_td_scale_rate(&tree->im, node, read_object(node, tree->fields.pawn), tree->fields);
    };
});

const pcbench::Register active("set_active_move", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto* runtime = animtree_runtime(b.world, b.object("mesh"));
    auto& im = *runtime->impl();
    auto* node = b.object("self");
    im.nodes = tree->im.nodes;
    im.node_indices[node] = 0;
    im.children = tree->im.children;
    im.node_props.resize(1);
    im.node_props[0].tick = &tree->fields;
    im.blends = tree->im.blends;
    im.has_blend = tree->im.has_blend;
    im.init_done = im.init_ok = true;
    return [&b, tree, runtime, &im, node] {
        auto& blend = im.blends[0];
        blend.reset(blend.child_count, read_int(node, tree->fields.active_child));
        b.loose("ret") = runtime->set_active_move(node, int(b.loose("child")), b.loose("force") != 0);
    };
});

const pcbench::Register eye("eye", [](Bench& b) {
    return [&b] {
        const auto number = [&](const char* name, int n) { return b.number(name + std::string("+") + std::to_string(n)); };
        const auto vector = [&](const char* name) { return Vec3{number(name, 0), number(name, 4), number(name, 8)}; };
        auto* c = b.object("self");
        SkelMesh mesh;
        mesh.bones.resize(2);
        mesh.bones[0].parent = -1;
        mesh.bones[1].parent = 0;
        const auto place = [&](const char* name, int at) {
            BoneXform x;
            x.rot = {number(name, at), number(name, at + 4), number(name, at + 8), number(name, at + 12)};
            x.pos = {number(name, at + 16), number(name, at + 20), number(name, at + 24)};
            return x;
        };
        mesh.bones[1].ref = place("bones", 0x48 + 0xC);
        BoneXform local[] = {place("local", 0), place("local", 32)};
        EyeTurn turn{};
        turn.bone = 1;
        turn.target = vector("goal"), turn.up = vector("up");
        turn.reach = get_float(c, "MaxAngle") * 3.14159265f / 180.f;
        turn.strength = 1.f;
        turn.level = get_bool(c, "bDefineUpAxis");
        turn.axis_flipped = get_bool(c, "bInvertLookAtAxis"), turn.up_flipped = get_bool(c, "bInvertUpAxis");
        turn.apply(mesh, local);
        const auto now = xform_mul(local[0], local[1]);
        const Vec3 rows[] = {quat_rotate(now.rot, {1, 0, 0}), quat_rotate(now.rot, {0, 1, 0}), quat_rotate(now.rot, {0, 0, 1}), now.pos};
        for (int r = 0; r < 4; ++r) {
            const float v[] = {rows[r].x, rows[r].y, rows[r].z, r == 3 ? 1.f : 0.f};
            for (int k = 0; k < 4; ++k) b.number("out+" + std::to_string(16 * r + 4 * k)) = v[k];
        }
    };
});

const pcbench::Register one_bone("one_bone", [](Bench& b) {
    return [&b] {
        const auto number = [&](int at) { return b.number("local+" + std::to_string(at)); };
        auto* c = b.object("self");
        SkelMesh mesh;
        mesh.bones.resize(3);
        BoneXform local[3];
        for (int n = 0; n < 3; ++n) {
            mesh.bones[size_t(n)].parent = n == 1 ? 0 : -1;
            local[n].rot = {number(32 * n), number(32 * n + 4), number(32 * n + 8), number(32 * n + 12)};
            local[n].pos = {number(32 * n + 16), number(32 * n + 20), number(32 * n + 24)};
        }
        const auto turn = b.world.get_rot(c, "BoneRotation");
        const auto shift = get_vec(c, "BoneTranslation");
        switch (b.loose("mode")) {
        case 0: BoneTurn{1, quat_from_rot(turn), 1.f}.apply(local[1]); break;
        case 1: {
            HeadTurn head;
            head.head = 1, head.chest = 2;
            head.to_world = {0, 0, 0, 1};
            head.least = head.most = -turn.roll;
            head.yaw_strength = 1.f;
            head.apply(mesh, local);
            break;
        }
        default: BoneShift{1, shift, b.loose("mode") == 2, 1.f}.apply(mesh, local);
        }
        const auto now = xform_mul(local[0], local[1]);
        const Vec3 rows[] = {quat_rotate(now.rot, {1, 0, 0}), quat_rotate(now.rot, {0, 1, 0}), quat_rotate(now.rot, {0, 0, 1}), now.pos};
        for (int r = 0; r < 4; ++r) {
            const float v[] = {rows[r].x, rows[r].y, rows[r].z, r == 3 ? 1.f : 0.f};
            for (int k = 0; k < 4; ++k) b.number("out+" + std::to_string(16 * r + 4 * k)) = v[k];
        }
    };
});

// Nine poses over a chain of four bones, of which 1 and 3 have poses.
const pcbench::Register aim_pose("aim_pose", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto mesh = std::make_shared<SkelMesh>();
    auto list = std::make_shared<std::vector<AimBone>>();
    auto poses = std::make_shared<std::vector<float>>(130);
    auto& im = tree->im;
    constexpr int parents[] = {-1, 0, 1, 2};
    mesh->bones.resize(4);
    for (int n = 0; n < 4; ++n) {
        mesh->bones[size_t(n)].parent = parents[n];
        list->push_back({uint16_t(n), int16_t(parents[n]), n & 1 ? reinterpret_cast<const uint8_t*>(poses->data() + 65 * (n / 2)) : nullptr});
    }
    im.aims.push_back({0, AnimTreeRuntime::Impl::AimNode::Source::Script, false, false});
    im.aims[0].bones = list;
    AimLayout layout;
    for (int x = 0; x < 3; ++x)
        for (int y = 0; y < 3; ++y) layout.pose[x][y] = 8 + 28 * (3 * x + 2 - y);
    layout.move = 16;
    return [&b, tree, mesh, list, poses, layout, &im] {
        const auto at = [&](const std::string& key, int k) -> float& { return b.number(key + "+" + std::to_string(4 * k)); };
        for (int c = 0; c < 2; ++c)
            for (int k = 0; k < 63; ++k) (*poses)[size_t(65 * c + 2 + k)] = at("poses", 65 * c + 2 + k);
        auto& aim = im.aims[0];
        const auto wanted = apt::property(b.object("self"), "Aim");
        aim.x = wanted.field("X").as<float>(PropKind::Float);
        aim.y = wanted.field("Y").as<float>(PropKind::Float);
        for (int k = 0; k < 2; ++k) aim.across[k] = at("profile", 2 + k), aim.up[k] = at("profile", 4 + k);
        PoseAcc pose;
        pose.reset(4);
        for (int n = 0; n < 4; ++n) {
            pose.rot[size_t(n)] = {at("child", 8 * n), at("child", 8 * n + 1), at("child", 8 * n + 2), at("child", 8 * n + 3)};
            pose.pos[size_t(n)] = {at("child", 8 * n + 4), at("child", 8 * n + 5), at("child", 8 * n + 6)};
            pose.weight[size_t(n)] = 1.f;
        }
        AimPose out;
        std::vector<BoneXform> comp;
        if (aim_of(&im, 0, out)) out.apply(layout, *mesh, nullptr, pose, comp);
        for (int n = 0; n < 4; ++n) {
            const auto& q = pose.rot[size_t(n)];
            const auto& p = pose.pos[size_t(n)];
            const float v[] = {q.x, q.y, q.z, q.w, p.x, p.y, p.z};
            for (int k = 0; k < 7; ++k) at("atom", 8 * n + k) = v[k];
        }
    };
});

// The pose of a clip of three bones without tracks: the eyes, the camera and a hand.
const pcbench::Register clip_pose("clip_pose", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto mesh = std::make_shared<MeshEntry>();
    auto sequence = std::make_shared<AnimSequence>();
    auto offset = std::make_shared<PoseOffset>();
    auto& im = tree->im;
    auto* node = b.object("self");
    mesh->mesh.bones.resize(3);
    im.mesh_entry = mesh.get();
    im.eye_joint = 0, im.camera_joint = 1;
    im.node_props[0].camera_delta = prop(node, "bDeltaCameraAnimation");
    im.node_props[0].no_weapon_pose = prop(node, "bForceNoWeaponPose");
    im.seq_states.resize(1);
    offset->row = {-1, 0, 1};
    offset->rows = {{{0, 0, 0, 1}, {1, 2, 3}}, {{0, 0, 0, 1}, {4, 5, 6}}};
    im.weapon_pose.profiles = {offset};
    im.weapon_pose.built = {1};
    return [&b, tree, mesh, sequence, &im, node] {
        const auto field = [](const char* name, int at) { return name + std::string("+") + std::to_string(at); };
        im.weapon_pose.node = get_object(node, "WeaponPoseOffsetNode");
        if (auto* pose = im.weapon_pose.node)
            im.weapon_pose.disabled = prop(pose, "bDisable"), im.weapon_pose.index = prop(pose, "ActivePoseProfileIndex");
        SeqBinding clip(*sequence);
        clip.every_weapon = get_bool(b.object("set"), "bIsCommonAnimSet");
        for (int n = 0; n < 3; ++n) {
            auto& x = mesh->mesh.bones[size_t(n)].ref;
            float* parts[] = {&x.rot.x, &x.rot.y, &x.rot.z, &x.rot.w, &x.pos.x, &x.pos.y, &x.pos.z};
            for (int k = 0; k < 7; ++k) *parts[k] = b.number(field("clip", 32 * n + 4 * k));
        }
        const auto in = clip_inputs(&im, 0, clip);
        PoseSampler sampler{0.f, 1.f, false, true};
        for (int n = 0; n < 3; ++n) {
            const auto x = in.pose.bone(size_t(n), sampler, nullptr);
            const float parts[] = {x.rot.x, x.rot.y, x.rot.z, x.rot.w, x.pos.x, x.pos.y, x.pos.z};
            for (int k = 0; k < 7; ++k) b.number(field("out", 32 * n + 4 * k)) = parts[k];
        }
    };
});

// A tree of two nodes: the one that keeps bones at their rest, above a clip with one key for each of six bones.
const pcbench::Register rest_bones("rest_bones", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto mesh = std::make_shared<MeshEntry>();
    auto sequence = std::make_shared<AnimSequence>();
    auto clip = std::make_shared<SeqBinding>(*sequence);
    auto& im = tree->im;
    auto* leaf = b.object("clip");
    mesh->mesh.bones.resize(6);
    sequence->tracks.resize(6);
    clip->bone_track_offsets = {0};
    for (int n = 0; n < 6; ++n) {
        sequence->tracks[size_t(n)].pos.resize(1);
        sequence->tracks[size_t(n)].rot.resize(1);
        clip->tracks_of_bone.push_back({n});
        clip->bone_tracks.push_back(n);
        clip->bone_track_offsets.push_back(n + 1);
    }
    im.mesh_entry = mesh.get();
    im.nodes = {b.object("self"), leaf};
    im.kinds = {kind_of(b.object("self")), Kind::Sequence};
    im.child_indices = {{1}, {}};
    im.node_props.resize(2);
    im.node_props[1].anim_seq_name = prop(leaf, "AnimSeqName");
    im.has_sequence = {0, 1};
    im.node_sequences = {nullptr, leaf};
    im.node_sequence_name = {Name{}, read_name(leaf, im.node_props[1].anim_seq_name)};
    im.sequence_entries = {nullptr, clip.get()};
    im.seq_states.resize(2);
    return [&b, tree, mesh, sequence, clip, &im] {
        const auto place = [&](const std::string& name, int at, Quat& q, Vec3& p) {
            float* parts[] = {&q.x, &q.y, &q.z, &q.w, &p.x, &p.y, &p.z};
            for (int k = 0; k < 7; ++k) *parts[k] = b.number(name + "+" + std::to_string(at + 4 * k));
        };
        for (int n = 0; n < 6; ++n) {
            auto& track = sequence->tracks[size_t(n)];
            auto& ref = mesh->mesh.bones[size_t(n)].ref;
            Quat q = track.rot[0];
            place("pose", 32 * n, q, track.pos[0]);
            track.rot.set(0, {-q.x, -q.y, -q.z, q.w});  // a clip keeps the opposite turn, sample_track gives it back
            place("bones", 0x48 * n + 0xC, ref.rot, ref.pos);
        }
        im.ignored.clear();
        for (int n = 0; n < 5 && b.given("rest+0"); ++n) im.ignored.push_back({0, size_t(b.loose("rest+" + std::to_string(4 * n)))});
        if (b.given("fed")) im.child_indices[0][0] = b.loose("fed") ? 1 : -1;
        decltype(AnimCache::planning) memory;
        memory.masks.assign(2, PoseScratch::unused);
        PosePlan plan;
        plan.mesh = plan.reference = &mesh->mesh;
        PlanWriter writer{&im, false, plan, memory};
        writer.visit(0, 1.f, writer.acquire(), 0);
        PoseWork work;
        BoneXform out[6];
        evaluate_pose(plan, BoneSet::first(6), work, out);
        for (int n = 0; n < 6; ++n) {
            const auto& x = out[n];
            const float parts[] = {x.rot.x, x.rot.y, x.rot.z, x.rot.w, x.pos.x, x.pos.y, x.pos.z, 1.f};  // no bone of ours has a size
            for (int k = 0; k < 8; ++k) b.number("out+" + std::to_string(32 * n + 4 * k)) = parts[k];
        }
    };
});

// A blend of three children, the second a blend of two. Four clips with one key for each bone, and two for the root.
const pcbench::Register blend_pose("blend_pose", [](Bench& b) {
    constexpr int kBones = 4;
    struct Parts {
        MeshEntry mesh;
        std::array<AnimSequence, 4> sequences;
        std::vector<std::unique_ptr<SeqBinding>> clips;
    };
    auto tree = std::make_shared<OneNode>(b);
    auto parts = std::make_shared<Parts>();
    auto& im = tree->im;
    parts->mesh.mesh.bones.resize(kBones);
    for (auto& sequence : parts->sequences) {
        sequence.tracks.resize(kBones);
        parts->clips.push_back(std::make_unique<SeqBinding>(sequence));
        auto& clip = *parts->clips.back();
        clip.bone_track_offsets = {0};
        for (int n = 0; n < kBones; ++n) {
            sequence.tracks[size_t(n)].pos.resize(n ? 1 : 2);
            sequence.tracks[size_t(n)].rot.resize(1);
            clip.tracks_of_bone.push_back({n});
            clip.bone_tracks.push_back(n);
            clip.bone_track_offsets.push_back(n + 1);
        }
    }
    im.mesh_entry = &parts->mesh;
    im.nodes = {b.object("self"), b.object("inner")};
    im.kinds = {kind_of(im.nodes[0]), kind_of(im.nodes[1])};
    im.child_indices = {{2, 1, 3}, {4, 5}, {}, {}, {}, {}};
    im.node_props.resize(6);
    im.blends.resize(6);
    im.blends[1].reset(2, 0);
    im.has_blend = {1, 1, 0, 0, 0, 0};
    im.has_sequence = {0, 0, 1, 1, 1, 1};
    im.node_sequences = {nullptr, nullptr};
    im.node_sequence_name.resize(2);
    im.sequence_entries = {nullptr, nullptr};
    im.seq_states.resize(6);
    for (int c = 0; c < 4; ++c) {
        auto* leaf = b.object("clip" + std::to_string(c));
        auto& fields = im.node_props[size_t(2 + c)];
        fields.anim_seq_name = prop(leaf, "AnimSeqName");
        fields.root_bone_option = prop(leaf, "RootBoneOption");
        im.nodes.push_back(leaf);
        im.kinds.push_back(Kind::Sequence);
        im.node_sequences.push_back(leaf);
        im.node_sequence_name.push_back(read_name(leaf, fields.anim_seq_name));
        im.sequence_entries.push_back(parts->clips[size_t(c)].get());
        auto& state = im.seq_states[size_t(2 + c)];
        state.prev_time = 0.f, state.time = state.length = 1.f, state.looping = false;
    }
    return [&b, tree, parts, &im] {
        const auto at = [&](const std::string& name, int n) -> float& { return b.number(name + "+" + std::to_string(n)); };
        for (int c = 0; c < 4; ++c) {
            for (int n = 0; n < kBones; ++n) {
                auto& track = parts->sequences[size_t(c)].tracks[size_t(n)];
                const int key = 128 * c + 32 * n;
                // A clip keeps the opposite turn, sample_track gives it back.
                track.rot.set(0, {-at("pose", key), -at("pose", key + 4), -at("pose", key + 8), at("pose", key + 12)});
                if (n) track.pos[0] = {at("pose", key + 16), at("pose", key + 20), at("pose", key + 24)};
                else track.pos[0] = {}, track.pos[1] = {at("way", 12 * c), at("way", 12 * c + 4), at("way", 12 * c + 8)};
            }
        }
        for (int n = 0; n < 2; ++n) {
            const auto children = apt::property(im.nodes[size_t(n)], "Children");
            for (int k = 0; k < children.array().num; ++k) im.blends[size_t(n)].weight[size_t(k)] = children.element(k).field("Weight").as<float>(PropKind::Float);
        }
        decltype(AnimCache::planning) memory;
        memory.masks.assign(6, PoseScratch::unused);
        PosePlan plan;
        plan.mesh = plan.reference = &parts->mesh.mesh;
        PlanWriter writer{&im, true, plan, memory};
        writer.visit(0, 1.f, writer.acquire(), 0);
        PoseWork work;
        BoneXform out[kBones];
        evaluate_pose(plan, BoneSet::first(kBones), work, out);
        for (int n = 1; n < kBones; ++n) {
            const auto& x = out[n];
            const float values[] = {x.rot.x, x.rot.y, x.rot.z, x.rot.w, x.pos.x, x.pos.y, x.pos.z};
            for (int k = 0; k < 7; ++k) at("out", 32 * n + 4 * k) = values[k];
        }
        const auto& sum = memory.sums.front();
        b.loose("flag") = sum.weight > 0.f;
        const float way[] = {sum.delta.x, sum.delta.y, sum.delta.z};
        for (int k = 0; k < 3; ++k) at("root", 16 + 4 * k) = sum.weight > 0.f ? way[k] / sum.weight : 0.f;
    };
});

// Two clips under a mask, with one key for each bone and two for the root.
const pcbench::Register masked_clips("mask_pose", [](Bench& b) {
    constexpr int kBones = 4;
    struct Parts {
        MeshEntry mesh;
        std::array<AnimSequence, 2> sequences;
        std::vector<std::unique_ptr<SeqBinding>> clips;
    };
    auto tree = std::make_shared<OneNode>(b);
    auto parts = std::make_shared<Parts>();
    auto& im = tree->im;
    parts->mesh.mesh.bones.resize(kBones);
    for (auto& sequence : parts->sequences) {
        sequence.tracks.resize(kBones);
        parts->clips.push_back(std::make_unique<SeqBinding>(sequence));
        auto& clip = *parts->clips.back();
        clip.bone_track_offsets = {0};
        for (int n = 0; n < kBones; ++n) {
            sequence.tracks[size_t(n)].pos.resize(n ? 1 : 2);
            sequence.tracks[size_t(n)].rot.resize(1);
            clip.tracks_of_bone.push_back({n});
            clip.bone_tracks.push_back(n);
            clip.bone_track_offsets.push_back(n + 1);
        }
    }
    im.mesh_entry = &parts->mesh;
    im.kinds = {kind_of(im.nodes[0])};
    im.child_indices = {{1, 2}, {}, {}};
    im.node_props.resize(3);
    im.node_props[0].child2_weight = prop(im.nodes[0], "Child2Weight");
    im.blends.resize(3);
    im.has_blend = {0, 0, 0};
    im.has_sequence = {0, 1, 1};
    im.node_sequences = {nullptr};
    im.node_sequence_name.resize(1);
    im.sequence_entries = {nullptr};
    im.seq_states.resize(3);
    im.masks.resize(3);
    im.masks[0] = std::make_unique<BoneMask>();
    for (int c = 0; c < 2; ++c) {
        auto* leaf = b.object("clip" + std::to_string(c));
        auto& fields = im.node_props[size_t(1 + c)];
        fields.anim_seq_name = prop(leaf, "AnimSeqName");
        fields.root_bone_option = prop(leaf, "RootBoneOption");
        im.nodes.push_back(leaf);
        im.kinds.push_back(Kind::Sequence);
        im.node_sequences.push_back(leaf);
        im.node_sequence_name.push_back(read_name(leaf, fields.anim_seq_name));
        im.sequence_entries.push_back(parts->clips[size_t(c)].get());
        auto& state = im.seq_states[size_t(1 + c)];
        state.prev_time = 0.f, state.time = state.length = 1.f, state.looping = false;
    }
    return [&b, tree, parts, &im] {
        const auto at = [&](const std::string& name, int n) -> float& { return b.number(name + "+" + std::to_string(n)); };
        for (int c = 0; c < 2; ++c) {
            for (int n = 0; n < kBones; ++n) {
                auto& track = parts->sequences[size_t(c)].tracks[size_t(n)];
                const int key = 128 * c + 32 * n;
                // A clip keeps the opposite turn, sample_track gives it back.
                track.rot.set(0, {-at("pose", key), -at("pose", key + 4), -at("pose", key + 8), at("pose", key + 12)});
                if (n) track.pos[0] = {at("pose", key + 16), at("pose", key + 20), at("pose", key + 24)};
                else track.pos[0] = {}, track.pos[1] = {at("way", 12 * c), at("way", 12 * c + 4), at("way", 12 * c + 8)};
            }
        }
        const auto shares = apt::property(im.nodes[0], "Child2PerBoneWeight");
        auto& mask = *im.masks[0];
        mask.weight.resize(kBones);
        for (int n = 0; n < kBones; ++n) mask.weight[size_t(n)] = shares.element(n).as<float>(PropKind::Float);
        mask.sort_bones();
        decltype(AnimCache::planning) memory;
        memory.masks.assign(3, PoseScratch::unused);
        PosePlan plan;
        plan.mesh = plan.reference = &parts->mesh.mesh;
        PlanWriter writer{&im, true, plan, memory};
        writer.visit(0, 1.f, writer.acquire(), 0);
        PoseWork work;
        BoneXform out[kBones];
        evaluate_pose(plan, BoneSet::first(kBones), work, out);
        for (int n = 1; n < kBones; ++n) {
            const auto& x = out[n];
            const float values[] = {x.rot.x, x.rot.y, x.rot.z, x.rot.w, x.pos.x, x.pos.y, x.pos.z};
            for (int k = 0; k < 7; ++k) at("out", 32 * n + 4 * k) = values[k];
        }
        const auto& sum = memory.sums.front();
        b.loose("flag") = sum.weight > 0.f;
        const float way[] = {sum.delta.x, sum.delta.y, sum.delta.z};
        for (int k = 0; k < 3; ++k) at("root", 16 + 4 * k) = sum.weight > 0.f ? way[k] / sum.weight : 0.f;
    };
});

// A clip of two bones with two keys each, at its start and at its end.
const pcbench::Register clip_root("clip_root", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto mesh = std::make_shared<MeshEntry>();
    auto sequence = std::make_shared<AnimSequence>();
    auto clip = std::make_shared<SeqBinding>(*sequence);
    auto& im = tree->im;
    auto* node = b.object("self");
    mesh->mesh.bones.resize(2);
    sequence->tracks.resize(2);
    sequence->pc_keys = true;
    for (auto& track : sequence->tracks) track.pos.resize(2), track.rot.resize(2);
    clip->bone_tracks = {0, 1};
    clip->bone_track_offsets = {0, 1, 2};
    im.mesh_entry = mesh.get();
    im.td_player = im.new_poses = true;
    im.node_props[0].root_bone_option = prop(node, "RootBoneOption");
    im.node_props[0].root_rotation_option = prop(node, "RootRotationOption");
    im.node_props[0].root = root_props(node);
    im.seq_states.resize(1);
    return [&b, tree, mesh, sequence, clip, &im, node] {
        const auto place = [&](const char* name, int at, Quat& q, Vec3& p) {
            float* parts[] = {&q.x, &q.y, &q.z, &q.w, &p.x, &p.y, &p.z};
            for (int i = 0; i < 7; ++i) *parts[i] = b.number(name + std::string("+") + std::to_string(at + 4 * i));
        };
        const char* keys[2][2] = {{"first", "now"}, {"bone", "bone"}};
        for (int n = 0; n < 2; ++n)
            for (int k = 0; k < 2; ++k) {
                auto& track = sequence->tracks[size_t(n)];
                Quat q = track.rot[size_t(k)];
                place(keys[n][k], 0, q, track.pos[size_t(k)]);
                track.rot.set(size_t(k), q);
            }
        place("rest", 0xC, mesh->mesh.bones[0].ref.rot, mesh->mesh.bones[0].ref.pos);
        clip->bone_track_offsets[0] = b.loose("tracks+0") ? 1 : 0;
        auto& state = im.seq_states[0];
        state.time = get_float(node, "CurrentTime"), state.length = 2.f, state.looping = false;
        const auto in = clip_inputs(&im, 0, *clip);
        auto sampler = in.pose.sampler();
        for (int n = 0; n < 2; ++n) {
            const auto x = in.pose.bone(size_t(n), sampler, nullptr);
            const float s = n ? -1.f : 1.f;  // the same turn: the PC writes the opposite of all four numbers
            const float parts[] = {s*x.rot.x, s*x.rot.y, s*x.rot.z, s*x.rot.w, x.pos.x, x.pos.y, x.pos.z, 1.f};
            for (int k = 0; k < 8; ++k) b.number("out+" + std::to_string(32 * n + 4 * k)) = parts[k];
        }
    };
});

// The bones that keep their rest, found by name when the tree starts. Names 100 to 105 are the bones 0 to 5.
const pcbench::Register rest_names("rest_names", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto mesh = std::make_shared<MeshEntry>();
    tree->im.mesh_entry = mesh.get();
    tree->im.kinds = {kind_of(b.object("self"))};
    for (int n = 0; n < 6; ++n) mesh->bone_by_name["Bone" + std::to_string(100 + n)] = n;
    return [&b, tree, mesh] {
        Name wanted[3];
        for (int n = 0; n < 3; ++n) wanted[n] = names().make("Bone" + std::to_string(b.loose("names+" + std::to_string(8 * n))));
        auto* node = b.object("self");
        auto* list = reinterpret_cast<ScriptArray*>(node->props + prop(node, "BoneNames")->offset);
        const ScriptArray before = *list;
        list->data = wanted;
        list->num = list->max = 3;
        bind_ignored_transforms(&tree->im);
        *list = before;
        std::vector<uint32_t> found;
        for (const auto& bone : tree->im.ignored) found.push_back(uint32_t(bone.bone));
        std::sort(found.begin(), found.end());  // the order means nothing to ours
        b.loose("count") = uint32_t(found.size());
        for (size_t n = 0; n < 3; ++n) b.loose("bone" + std::to_string(n)) = n < found.size() ? found[n] : 0;
    };
});

// What the pawn sets on a clip after its slot has started it. A length of 0 is a clip that did not start.
const pcbench::Register clip_options("clip_options", [](Bench& b) {
    return [&b] {
        const bool started = b.number("length") != 0.f;
        if (started)
            me_set_custom_anim_options(b.world, b.object("slot"), b.object("seq"), b.loose("motion") != 0, b.loose("rotation") != 0);
        b.loose("ret") = started;
    };
});

// One tick of a control of a bone, by the walk that ticks the controls of a tree. `strength` is a node that gives the strength.
const pcbench::Register control("tick_control", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    auto* c = b.object("self");
    using Limb = AnimTreeRuntime::Impl::LimbControl;
    const bool springs = class_is(c, "TdSkelControlLazySpring");
    im.component = b.object("mesh");
    im.weapon_type = {};
    im.spring_disabled = prop(im.owner, "bDisableSkelControlSpring");
    im.td_bot = b.objects.count("mind") != 0;
    std::vector<int> gives;
    if (auto found = b.objects.find("strength"); found != b.objects.end()) {
        im.nodes = {found->second};
        im.node_props[0].tick = new AnimTreeRuntime::Impl::TickProps(found->second);
        gives = {0};
    }
    bind_control_fields(&im, c, springs);
    if (springs || class_is(c, "TdSkelControlRandom")) {
        im.turn_controls.push_back({c, 0, springs, true, gives});
    } else if (class_is(c, "TdSkelControlAim1p")) {
        im.arm_controls.push_back({c, 1, false});
    } else if (class_is(c, "TdSkelControlLookAt")) {
        im.eye_controls.push_back({c, 0, true, {}});
    } else {
        const bool recoil = class_is(c, "TdSkelControlRecoil"), wall = class_is(c, "TdSkelControlAgainstWall");
        Limb limb{c, recoil ? Limb::Kind::Recoil : wall ? Limb::Kind::Wall : Limb::Kind::Script, {}, false, false,
                  prop(c, "EffectorLocation"), prop(c, "EffectorLocationSpace"), {}, gives, 0.f, 0.f};
        limb.delay = prop(c, "RecoverDelay");
        limb.target = prop(c, "TargetLocation");
        im.limb_controls.push_back(limb);
        static MeshEntry straight;
        im.mesh_entry = &straight;
    }
    return [&b, tree, c] {
        auto& im = tree->im;
        im.node_relevant = {uint8_t(read_bool(im.nodes[0], im.node_props[0].tick->relevant))};
        core_natives_seed(b.loose("seed"));
        for (auto& arm : im.arm_controls) arm.right = get_byte(c, "AimingType") == 2;
        for (auto& limb : im.limb_controls) {
            if (limb.kind != Limb::Kind::Wall) continue;
            limb.left = get_bool(c, "bLeftHand");
            limb.low = get_vec(c, "MinLocation"), limb.high = get_vec(c, "MaxLocation"), limb.offset = get_vec(c, "HandOffset");
        }
        me_tick_controls(&im, b.number("dt"));
    };
});

// The node that holds the left hand at a weapon.
const pcbench::Register grip("tick_grip", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    auto* hand = b.object("hand");
    im.td_bot = b.loose("policeman");
    im.grip_node = 0;
    im.grip_off = prop(im.nodes[0], "bDisable");
    bind_control_fields(&im, hand, false);
    return [&b, tree, hand] {
        AnimTreeRuntime::Impl::LimbControl limb{};
        limb.object = hand;
        limb.blend_in = std::max(get_float(hand, "BlendInTime"), 0.f), limb.blend_out = std::max(get_float(hand, "BlendOutTime"), 0.f);
        tree->im.td_bot = b.loose("policeman");
        tick_grip(&tree->im, limb);
    };
});

const pcbench::Register offset("pose_offset", [](Bench& b) {
    return [&b] {
        const auto number = [&](const char* name, int n) -> float& { return b.number(name + std::string("+") + std::to_string(4 * n)); };
        PoseOffset change;
        change.row = {0};
        change.rows = {{{number("turn", 0), number("turn", 1), number("turn", 2), number("turn", 3)}, {number("turn", 4), number("turn", 5), number("turn", 6)}}};
        BoneXform x;
        float* parts[] = {&x.rot.x, &x.rot.y, &x.rot.z, &x.rot.w, &x.pos.x, &x.pos.y, &x.pos.z};
        for (int n = 0; n < 7; ++n) *parts[n] = number("atoms", n);
        change.apply(0, x);
        for (int n = 0; n < 7; ++n) number("atoms", n) = *parts[n];
    };
});

// A node that steps when the legs are left behind. Its two long steps are one clip here.
const pcbench::Register turn("tick_turn", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    auto* node = b.object("self");
    auto* step = b.object("step");
    auto* clip = b.object("clip");
    im.component = b.object("mesh");
    im.nodes = {node, step};
    im.child_indices = {{-1, -1, 1, -1, 1}, {}};
    im.has_sequence = {0, 1};
    im.node_sequences = {nullptr, clip};
    im.seq_states.resize(2);
    im.node_props.resize(2);
    im.node_props[1].tick = new AnimTreeRuntime::Impl::TickProps(step);
    im.node_props[1].anim_seq_name = prop(step, "AnimSeqName");
    im.node_props[1].clip = new AnimTreeRuntime::Impl::ClipProps(clip);
    im.node_sequence_name = {{}, read_name(step, im.node_props[1].anim_seq_name)};
    return [&b, tree, node, step, clip] {
        auto& im = tree->im;
        im.turns = {{0, get_float(node, "ExtendedRegionLimit"), prop(node, "PlayingTurnAnimation"), get_float(node, "LegTurnPerSecond")}};
        const int before = read_int(node, tree->fields.active_child);
        if (b.loose("left")) {  // the node lost its weight in the middle of a step
            write_bool(node, prop(node, "PlayingTurnAnimation"), true);
            b.vm.call(node, b.world.linker().find_function(node->cls, names().make("OnCeaseRelevant")), nullptr, true);
        }
        if (b.loose("finished")) {
            im.blends[0].target = before;
            end_turn(&im, b.loose("same") ? 1 : 2);
        } else {
            tick_turn(&im, 0, b.number("dt"), b.number("weight"));
        }
        if (const int now = read_int(node, tree->fields.active_child); now != before) b.loose("child") = uint32_t(now);
        write_float(node, prop(node, "LegTurnPerSecond"), im.turns[0].legs_per_second);
    };
});

// A node that draws one of its clips. `ended` is the child whose clip is over, or -1 to draw at once.
const pcbench::Register random_clip("random_clip", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    auto& im = tree->im;
    im.component = b.object("mesh");
    im.random_nodes = {0};
    im.child_indices.resize(1);
    im.node_props.resize(4);
    im.has_sequence = {0, 1, 1, 1};
    im.seq_states.resize(4);
    for (int n = 0; n < 3; ++n) {
        im.nodes.push_back(b.object("clip" + std::to_string(n)));
        im.child_indices[0].push_back(n + 1);
        im.node_props[size_t(n) + 1].tick = new AnimTreeRuntime::Impl::TickProps(im.nodes.back());
    }
    return [&b, tree] {
        auto& im = tree->im;
        auto* node = b.object("self");
        const auto& f = tree->fields;
        auto& blend = im.blends[0];
        blend.target = read_int(node, f.active_child);
        blend.blend_left = blend.blend_time = read_float(node, f.blend_left);
        const auto* children = read_array(node, f.children);
        const int stride = prop_element_stride(prop_inner(f.children));
        for (int c = 0; c < 3; ++c)
            std::memcpy(&blend.weight[size_t(c)], static_cast<uint8_t*>(children->data) + c * stride + f.child_weight->offset, 4);
        core_natives_seed(b.loose("seed"));
        if (const int ended = int(b.loose("ended")); ended < 0) choose_next_clip(&im, 0);
        else end_random_clip(&im, ended + 1);
        sync_td_slot_weights(node, blend, &f);
    };
});

// The pull of a hand on five bones: the shoulder, the arm, the forearm, the hand, and one that the hand can follow.
const pcbench::Register limb("limb", [](Bench& b) {
    return [&b] {
        const auto number = [&](const char* name, int n) -> float& { return b.number(name + std::string("+") + std::to_string(4 * n)); };
        auto* c = b.object("self");
        SkelMesh mesh;
        BoneXform local[5];
        for (int n = 0; n < 5; ++n) {
            SkelBone bone;
            bone.parent = n == 0 ? -1 : n == 4 ? 0 : n - 1;
            mesh.bones.push_back(bone);
            auto& x = local[n];
            float* parts[] = {&x.rot.x, &x.rot.y, &x.rot.z, &x.rot.w, &x.pos.x, &x.pos.y, &x.pos.z};
            for (int k = 0; k < 7; ++k) *parts[k] = number("local", 8 * n + k);
        }
        LimbPull pull;
        pull.arm = 1, pull.forearm = 2, pull.hand = 3;
        pull.from = int(b.loose("from"));
        pull.place = get_vec(c, "EffectorLocation");
        pull.elbow = get_vec(c, "JointTargetLocation");
        pull.elbow_on_arm = b.loose("on_arm");
        pull.strength = 1.f;
        pull.from_hand = get_bool(c, "bInvertBoneAxis");
        pull.joint_flipped = get_bool(c, "bInvertJointAxis");
        pull.keeps_roll = get_bool(c, "bDisableRotationAdjustment");
        pull.takes_turn = get_bool(c, "bTakeRotationFromEffectorSpace");
        pull.apply(mesh, local);
        BoneXform now = local[0];
        for (int n = 0; n < 3; ++n) {
            now = xform_mul(now, local[n + 1]);
            const Vec3 rows[] = {quat_rotate(now.rot, {1, 0, 0}), quat_rotate(now.rot, {0, 1, 0}), quat_rotate(now.rot, {0, 0, 1}), now.pos};
            for (int r = 0; r < 4; ++r) {
                const float v[] = {rows[r].x, rows[r].y, rows[r].z, r == 3 ? 1.f : 0.f};
                for (int k = 0; k < 4; ++k) number("out", 16 * n + 4 * r + k) = v[k];
            }
        }
    };
});

// The ground under a foot. The hip and the bones below it are 1, 2, 3 of `local`; the world of the bones is `world`.
const pcbench::Register foot_placement("foot_placement", [](Bench& b) {
    return [&b] {
        const auto number = [&](const char* name, int n) -> float& { return b.number(name + std::string("+") + std::to_string(4 * n)); };
        const auto point = [&](const char* name, int n) { return Vec3{number(name, n), number(name, n + 1), number(name, n + 2)}; };
        auto* c = b.object("self");
        auto* pawn = b.object("pawn");
        SkelMesh mesh;
        std::vector<BoneXform> local(4);
        for (int n = 0; n < 4; ++n) {
            SkelBone bone;
            bone.parent = n - 1;
            mesh.bones.push_back(bone);
            auto& x = local[size_t(n)];
            float* parts[] = {&x.rot.x, &x.rot.y, &x.rot.z, &x.rot.w, &x.pos.x, &x.pos.y, &x.pos.z};
            for (int k = 0; k < 7; ++k) *parts[k] = number("local", 8 * n + k);
        }
        const BoneSpace space{point("world", 12), {point("world", 0), point("world", 4), point("world", 8)}};
        LimbPull pull;
        pull.arm = 1, pull.forearm = 2, pull.hand = 3, pull.along_y = true;
        pull.from_hand = get_bool(c, "bInvertBoneAxis");
        pull.joint_flipped = get_bool(c, "bInvertJointAxis");
        pull.elbow = get_vec(c, "JointTargetLocation");
        WhoStands who;
        who.td_pawn = b.loose("td_pawn");
        who.slope = who.td_pawn && b.world.get_vec(pawn, "Floor").z != 1.f;
        who.settled = who.td_pawn && b.world.get_float(pawn, "SmoothOffset") == 0.f;
        who.dt = b.world.get_float(b.object("info"), "DeltaSeconds");
        std::vector<LimbPull> feet;
        place_foot(b.world, c, mesh, pull, space, local.data(), who, [&](const FootRay& ray) {
            const Vec3 ends[] = {ray.hip, ray.end};
            for (int n = 0; n < 2; ++n)
                number("ray", 3 * n) = ends[n].x, number("ray", 3 * n + 1) = ends[n].y, number("ray", 3 * n + 2) = ends[n].z;
            Ground ground;
            ground.hit = b.loose("met");
            ground.place = point("place", 0), ground.normal = point("normal", 0);
            return ground;
        }, &feet);
        for (auto& foot : feet) foot.strength = 1.f, foot.apply(mesh, local.data());
        BoneXform now = local[0];
        for (int n = 0; n < 3; ++n) {
            now = xform_mul(now, local[size_t(n) + 1]);
            const Vec3 rows[] = {quat_rotate(now.rot, {1, 0, 0}), quat_rotate(now.rot, {0, 1, 0}), quat_rotate(now.rot, {0, 0, 1}), now.pos};
            for (int r = 0; r < 4; ++r) {
                const float v[] = {rows[r].x, rows[r].y, rows[r].z, r == 3 ? 1.f : 0.f};
                for (int k = 0; k < 4; ++k) number("out", 16 * n + 4 * r + k) = v[k];
            }
        }
    };
});

// The arms of Faith in first person: which one follows the view, how much, and where to.
struct Arms {
    AnimTreeRuntime::Impl im;
    explicit Arms(Bench& b) {
        auto* pawn = b.object("pawn");
        im.world = &b.world;
        im.owner = pawn;
        im.owner_moves = prop(pawn, "Moves");
        im.owner_weapon = prop(pawn, "MyWeapon");
        im.walking_state = prop(pawn, "CurrentWalkingState");
        im.weapon_state = prop(pawn, "WeaponAnimState");
        im.against_wall = prop(pawn, "AgainstWallState");
    }
};
const pcbench::Register aim_mode("aim_mode", [](Bench& b) {
    auto arms = std::make_shared<Arms>(b);
    return [&b, arms] { b.loose("ret") = uint32_t(b.loose("looks") ? td_view_mode(&arms->im) : td_aim_mode(&arms->im, false)); };
});
const pcbench::Register arm_strength("arm_strength", [](Bench& b) {
    auto arms = std::make_shared<Arms>(b);
    auto& fields = arms->im.control_fields;
    auto* control = b.object("self");
    fields.strength = prop(control, "ControlStrength");
    fields.target = prop(control, "StrengthTarget");
    fields.left = prop(control, "BlendTimeToGo");
    return [&b, arms, control] {
        arms->im.arm_controls = {{control, 1, b.world.get_byte(control, "AimingType") == 2}};
        tick_arms(&arms->im, b.number("dt"));
    };
});
const pcbench::Register arm_way("arm_way", [](Bench& b) {
    return [&b] {
        const auto order = arm_aim(b.world, b.object("pawn"), b.world.get_rot(b.object("view"), "Rotation"));
        auto* control = b.object("self");
        auto turn = b.world.get_rot(control, "BoneRotation");
        turn.pitch = order.turn.pitch, turn.roll = order.turn.roll;
        b.world.set_rot(control, "BoneRotation", turn);
        b.world.set_vec(control, "BoneTranslation", order.reach);
    };
});
// A slot "self" with the clip "seq" as its channel, or "seq" alone. The tree is the one of the mesh, as in a scene.
AnimTreeRuntime* tree_of_clip(Bench& b, bool slot) {
    auto* runtime = animtree_runtime(b.world, b.object("mesh"));
    auto& im = *runtime->impl();
    auto* seq = b.object("seq");
    const size_t at = slot ? 1 : 0;
    im.nodes.assign(at + 1, nullptr);
    im.nodes[0] = b.object(slot ? "self" : "seq");
    im.nodes[at] = seq;
    im.node_indices.clear();
    for (size_t n = 0; n <= at; ++n) im.node_indices[im.nodes[n]] = int(n);
    im.kinds.assign(at + 1, Kind::Sequence);
    im.children.assign(at + 1, {});
    if (slot) im.kinds[0] = Kind::Slot, im.children[0] = {nullptr, seq};
    im.node_props.resize(at + 1);
    im.node_props[at].tick = new AnimTreeRuntime::Impl::TickProps(seq);
    im.node_props[at].anim_seq_name = prop(seq, "AnimSeqName");
    im.seq_states.assign(at + 1, {});
    im.has_sequence.assign(at + 1, 0);
    im.has_sequence[at] = 1;
    im.tick_weights.assign(at + 1, 0.f);
    im.node_issuing_notifies.assign(at + 1, 0);
    im.node_sequences.assign(at + 1, nullptr);
    im.node_sequence_name.assign(at + 1, {});
    im.sequence_entries.assign(at + 1, nullptr);
    im.init_done = im.init_ok = true;
    return runtime;
}
Name loose_name(Bench& b, const char* key) {
    Name name;
    std::memcpy(&name, &b.loose(std::string(key) + "+0"), 4);
    std::memcpy(reinterpret_cast<uint8_t*>(&name) + 4, &b.loose(std::string(key) + "+4"), 4);
    return name;
}
const pcbench::Register set_clip("set_anim", [](Bench& b) {
    auto* runtime = tree_of_clip(b, false);
    return [&b, runtime] { runtime->set_anim(b.object("seq"), loose_name(b, "name")); };
});
const pcbench::Register scene_slot("scene_slot", [](Bench& b) {
    auto* runtime = tree_of_clip(b, true);
    return [&b, runtime] {
        auto* seq = b.object("seq");
        runtime->set_anim(seq, get_name(seq, "AnimSeqName"));
        runtime->scene_clip(b.object("self"), int(b.loose("channel")), loose_name(b, "name"), b.number("place"), b.loose("loops") != 0);
    };
});
const pcbench::Register play_in_slot("play_in_slot", [](Bench& b) {
    auto* runtime = tree_of_clip(b, true);
    auto& im = *runtime->impl();
    auto *slot = b.object("self"), *next = b.object("next"), *mesh = b.object("mesh");
    im.nodes.push_back(next);
    im.node_indices[next] = 2;
    im.kinds.push_back(Kind::Sequence);
    im.children.push_back({});
    im.children[0].push_back(next);
    im.child_indices = {{-1, 1, 2}, {}, {}};
    im.node_props.resize(3);
    im.node_props[2].tick = new AnimTreeRuntime::Impl::TickProps(next);
    im.node_props[2].anim_seq_name = prop(next, "AnimSeqName");
    im.node_props[0].tick = new AnimTreeRuntime::Impl::TickProps(slot);
    for (size_t n = 1; n < 3; ++n) im.node_props[n].clip = new AnimTreeRuntime::Impl::ClipProps(b.object("clip0"));
    im.global_scale = prop(mesh, "GlobalAnimRateScale");
    im.seq_states.resize(3);
    im.has_sequence = {0, 1, 1};
    im.tick_weights.assign(3, 0.f);
    im.node_issuing_notifies.assign(3, 0);
    im.node_sequences.assign(3, nullptr);
    im.node_sequence_name.assign(3, {});
    im.sequence_entries.assign(3, nullptr);
    im.slot_sequence.assign(3, nullptr);
    im.has_blend = {1, 0, 0};
    im.blends.resize(3);
    return [&b, runtime, slot] {
        auto& im = *runtime->impl();
        const auto& f = *im.node_props[0].tick;
        // The next row gives the clips other names.
        im.sequence_lookup = {};
        im.node_sequences.assign(3, nullptr);
        im.node_sequence_name.assign(3, {});
        auto& blend = im.blends[0];
        blend.reset(3, 0);
        blend.target = read_int(slot, f.target_child);
        blend.blend_left = blend.blend_time = read_float(slot, f.blend_left);
        const auto* children = read_array(slot, f.children);
        const int stride = prop_element_stride(prop_inner(f.children));
        for (int c = 0; c < 3; ++c)
            std::memcpy(&blend.weight[size_t(c)], static_cast<uint8_t*>(children->data) + c * stride + f.child_weight->offset, 4);
        const float length = runtime->play_custom_anim(slot, loose_name(b, "name"), b.number("rate"), b.number("in"), b.number("out"), b.loose("loop") != 0, b.loose("over") != 0, 0.f);
        b.number("ret") = length;
        // Ours keeps the clip beside the node.
        for (int n = 1; n < 3; ++n) write_object(im.nodes[size_t(n)], prop(im.nodes[size_t(n)], "AnimSeq"), im.node_sequences[size_t(n)]);
    };
});
const pcbench::Register notify_sound("notify_sound", [](Bench& b) {
    auto* sound = b.object("sound");
    return [&b, sound] {
        write_bool(sound, prop(sound, "bUseOwnerLocation"), me_notify_follows(b.world, b.object("self")));
        b.world.set_float(sound, "SubtitlePriority", me_notify_subtitle_priority);
    };
});
// Another model for a body, asked by a script. "&new" or no object at all.
const pcbench::Register set_model("set_model", [](Bench& b) {
    auto* self = b.object("self");
    Function* fn = b.world.linker().find_function(self->cls, names().make("SetSkeletalMesh"));
    return [&b, self, fn] {
        animtree_runtime(b.world, self);
        std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
        Object* model = b.loose("asked") ? b.object("new") : nullptr;
        for (Property* p : fn->own_props)
            if (p->pk == PropKind::Object && (p->prop_flags & CPF_Parm)) std::memcpy(parms.data() + p->offset, &model, sizeof model);
        b.vm.call(self, fn, parms.data(), true);
        b.loose("event.restart") = b.world.find_animtree_runtime(self) == nullptr;
    };
});
// The bones that the active profile of an aim node turns: 6 bones with the names of the case.
const pcbench::Register aim_bones("aim_bones", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b);
    return [&b, tree] {
        auto& im = tree->im;
        static MeshEntry body;
        body.mesh.bones.assign(6, {});
        body.bone_by_name.clear();
        for (size_t n = 0; n < 6; ++n) {
            const std::string at = "bones+" + std::to_string(72 * n);
            body.mesh.bones[n].parent = n ? int(b.loose("bones+" + std::to_string(72 * n + 56))) : -1;
            Name name;
            std::memcpy(&name, &b.loose(at), 4);
            std::memcpy(reinterpret_cast<uint8_t*>(&name) + 4, &b.loose("bones+" + std::to_string(72 * n + 4)), 4);
            body.bone_by_name[names().str(name)] = int(n);
        }
        im.nodes = {b.object("self")};
        im.mesh_entry = &body;
        AnimTreeRuntime::Impl::AimNode aim{};
        const int index = get_int(b.object("self"), "CurrentProfileIndex");
        for (int p = 0; p < 4; ++p) {  // the model has the same two, the other way round
            const auto profiles = apt::property(b.object(p < 2 ? "self" : "model"), "Profiles");
            const auto list = profiles.element(p & 1).field("AimComponents");
            array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(list.data)), 4, prop_element_stride(prop_inner(list.property)));
            for (int n = 0; n < 4; ++n) {
                auto* name = const_cast<uint8_t*>(list.element(n).field("BoneName").data);
                const std::string at = "parts" + std::to_string(p < 2 ? p : 3 - p) + "+";
                std::memcpy(name, &b.loose(at + std::to_string(260 * n)), 4);
                std::memcpy(name + 4, &b.loose(at + std::to_string(260 * n + 4)), 4);
            }
        }
        bind_aim(&im, aim, index);
        Object* model = get_object(b.object("self"), "TemplateNode");
        const auto parts = apt::property(model ? model : b.object("self"), "Profiles").element(index).field("AimComponents");
        b.loose("event.bones") = b.loose("event.parts") = 0;
        for (const auto& bone : *aim.bones) {
            b.loose("event.bones") |= 1u << bone.bone;
            for (int n = 0; bone.poses && n < 4; ++n)
                if (parts.element(n).data == bone.poses) b.loose("event.parts") |= uint32_t(n + 1) << (4 * bone.bone);
        }
    };
});
}  // namespace
