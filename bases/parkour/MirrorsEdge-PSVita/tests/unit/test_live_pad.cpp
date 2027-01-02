// Live PS Vita pad: stick bindings, pad transcripts and the full gameplay
// button path (LocalPlayer::apply_live_keys). The synthetic cases need no
// data; the W1 cases run the real cooked bindings in a forked child and print
// SKIP without AMR_W1_FIGHT_PACKAGES and AMR_W1_COALESCED.
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>
#include <sstream>
#include <vector>

#include "core/game.h"
#include "core/package.h"
#include "core/scenario.h"
#include "core/ui_runtime.h"
#include "vita/pad_ui.h"
#include "player_fixture.h"

#ifndef AMR_SOURCE_DIR
#define AMR_SOURCE_DIR "."
#endif

#if !defined(__vita__) && !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace amr;

TEST(live_pad_fixed_recording_validates_duration_count_and_context) {
    const std::string rows =
        "0.0333333333 128 0 128 128 0 0x10\n"
        "0.0333333333 128 128 128 128 1\n";
    std::vector<PadSample> samples;
    std::string why;
    CHECK(vita::fixed_pad_recording(rows, 2, 1.f/30, &samples, &why));
    CHECK(samples.size() == 2);
    if (samples.size() == 2) {
        CHECK(samples[0].buttons == kLivePadL && samples[0].ly == 0);
        CHECK(samples[1].buttons == kLivePadSquare);
    }
    CHECK(!vita::fixed_pad_recording(rows, 0, 1.f/30, &samples, &why));
    CHECK(!vita::fixed_pad_recording(rows, 3, 1.f/30, &samples, &why));
    CHECK(!vita::fixed_pad_recording(rows, 2, 1.f/60, &samples, &why));
    CHECK(!vita::fixed_pad_recording(rows + "bad\n", 3, 1.f/30, &samples, &why));
    CHECK(samples.size() == 2);
}

TEST(live_pad_ui_preserves_physical_bindings_and_dead_zone) {
    using vita::pad_ui_buttons;
    CHECK_EQ(pad_ui_buttons(0, 90, 166, 166, 90, false), 0u);
    CHECK_EQ(pad_ui_buttons(0, 89, 167, 167, 89, false),
             ui_button(UiButton::MoveLeft) | ui_button(UiButton::MoveDown) |
             ui_button(UiButton::CameraRight) | ui_button(UiButton::CameraUp));
    CHECK_EQ(pad_ui_buttons(kLivePadCross | kLivePadSquare, 128, 128, 128, 128, false),
             ui_button(UiButton::Accept) | ui_button(UiButton::LeftFace));
    CHECK_EQ(pad_ui_buttons(kLivePadSelect, 128, 128, 128, 128, true),
             ui_button(UiButton::Select) | ui_button(UiButton::Start));
    CHECK_EQ(pad_ui_buttons(kLivePadR | kLivePadL | kLivePadDpadRight, 128, 128, 128, 128, false),
             ui_button(UiButton::RightShoulder) | ui_button(UiButton::LeftShoulder) |
             ui_button(UiButton::Right));
}

TEST(pad_binding_matches_cooked_endpoints_and_dead_zones) {
    CHECK_EQ(pad_binding_axis(128, false, .3f), 0.f);
    CHECK_EQ(pad_binding_axis(0, true, .3f), 1.f);
    CHECK_EQ(pad_binding_axis(255, false, .3f), 1.f);
    CHECK_EQ(pad_binding_axis(0, false, .3f), -1.f);
    CHECK_EQ(pad_binding_axis(160, false, .3f), 0.f);
    CHECK(pad_binding_axis(160, false, .2f) > 0.f);
    CHECK_NEAR(pad_binding_axis(0, false, .2f, .8f), -.8f, 1e-6);
}
TEST(pad_transcript_rejects_malformed_samples_without_partial_output) {
    std::vector<PadSample> rows;
    std::string why;
    CHECK(parse_pad_script("# replay\n0.02 128 0 255 128 1\n0.04 128 128 128 128 0 # release\n", &rows, &why));
    CHECK_EQ(rows.size(), size_t(2));
    CHECK(rows[0].context_down && !rows[1].context_down);
    CHECK_EQ(rows[1].dt, .04f);
    for (auto text : {"", "0 128 0 128 128 0", ".2 128 0 128 128 0", ".02 256 0 128 128 0",
                      ".02 128 0 128 128 2", ".02 128 0 128 128", ".02 128 0 128 128 0 extra",
                      "nan 128 0 128 128 0", ".02 128 0 128 128 0\ninvalid"}) {
        CHECK(!parse_pad_script(text, &rows, &why));
        CHECK_EQ(rows.size(), size_t(2));
    }
}

// --- Button mask, mapping and clause allowlist ------------------------------

TEST(live_pad_buttons_map_to_cooked_xbox_keys_and_never_back) {
    const std::pair<uint32_t, const char*> expected[] = {
        {kLivePadCross, "XboxTypeS_A"},
        {kLivePadSquare, "XboxTypeS_X"},
        {kLivePadCircle, "XboxTypeS_RightShoulder"},
        {kLivePadTriangle, "XboxTypeS_LeftShoulder"},
        {kLivePadL, "XboxTypeS_LeftTrigger"},
        {kLivePadR, "XboxTypeS_RightTrigger"},
        {kLivePadDpadDown, "XboxTypeS_B"},
        {kLivePadDpadLeft, "XboxTypeS_RightThumbstick"},
        {kLivePadDpadRight, "XboxTypeS_Y"},
        {kLivePadDpadUp, "XboxTypeS_DPad_Up"},
        {kLivePadSelect, "XboxTypeS_LeftThumbstick"},
    };
    uint32_t all = 0;
    for (const auto& [bit, key] : expected) {
        CHECK(live_pad_button_key(bit) && !std::strcmp(live_pad_button_key(bit), key));
        CHECK(!(all & bit));
        all |= bit;
    }
    CHECK_EQ(all, kLivePadAllButtons);
    for (int bit = 0; bit < 32; ++bit) {
        const char* key = live_pad_button_key(1u << bit);
        CHECK(!key || std::strcmp(key, "XboxTypeS_Back"));
        CHECK_EQ(key != nullptr, ((1u << bit) & kLivePadAllButtons) != 0);
    }
    CHECK(!live_pad_button_key(0));
    CHECK(!live_pad_button_key(kLivePadCross | kLivePadSquare));
}

namespace {
// The winning (last) Xe-AliceInput.ini Engine.PlayerInput.Bindings commands of
// the mapped keys plus XboxTypeS_Back, verbatim from the shipped Coalesced_INT.bin.
const char* const kCookedCommands[] = {
    "CheshireCatAppear| TryToCancelMatinee | togglephysicsmode",  // XboxTypeS_Back
    "ChangeShrinkingMode | OnRelease UnShrinking | TiggerSprint true|OnRelease TiggerSprint false",
    "OnRelease SwimAttack|RangeWeaponFirePress|OnRelease RangeWeaponFireRelease | DiscardWatch|Button RightTrigger",
    "SwitchEmotion | TriggerDodge true | OnRelease TriggerDodge false | DiscardWatch | CycleFloatInputRB",
    "TurretCannonFire|OnRelease ShootPinball |ChargePinballCannon| SwimTurnBack180 | BoostRoll true|OnRelease "
    "BoostRoll false | PickUpActor | Pickup | DropCarried | use | push | EjectAliceFromCannon |FireGiantWeapon | "
    "VorpalBladeFirePress | OnRelease VorpalBladeFireRelease | QuitFPS  | StartContextAction | interactInLondonX | "
    "InteractBlockPiece",
    "TurretMineFire|GiantStomp | HobbyHorseFirePress | OnRelease HobbyHorseFireRelease | QuitFPS | DiscardWatch",
    "TryToSwitchRangeWeapon true | Button cA",
    "EnterFPSByRS | On bA Bugit  | On cA togglephysicsmode | On dA ToggleGhost | On eA StatUnitAndStatFPS | DiscardWatch",
    "OnRelease ToggleCloseFollowCamera | TriggerHysteria",
    "TogglePOI true | OnRelease TogglePOI false | ChangeCameraMode true | OnRelease ChangeCameraMode false | QuitFPS | "
    "DiscardWatch",
    "StartClockBombContextAction|TurretMineFire|CloneButtonPressed | GiantStompOnButtonB | OnRelease "
    "CloneButtonReleased | OnRelease  ExitFromCannon true|DropCarried| OnEndUpgradeUI | HeadSwitchEject | "
    "MoveBlockPieceB",
    "TurretCannonFire|Jump|EjectAliceFromCannon|DropCarried|use|push|LaunchFromJumpPad | OnRelease "
    "JumpButtonReleased | QuitFPS |TriggerBlock true| OnRelease TriggerBlock false | ToggleSonar | MoveBlockPieceA | "
    "DiscardWatch | FireGiantWeapon | CycleFloatInputA",
};

std::vector<std::string> split_clauses(const char* command) {
    std::vector<std::string> out;
    std::string text(command);
    size_t start = 0;
    while (start <= text.size()) {
        const size_t bar = text.find('|', start);
        std::string clause = text.substr(start, bar == std::string::npos ? std::string::npos : bar - start);
        const auto first = clause.find_first_not_of(" \t");
        if (first != std::string::npos)
            out.push_back(clause.substr(first, clause.find_last_not_of(" \t") - first + 1));
        if (bar == std::string::npos) break;
        start = bar + 1;
    }
    return out;
}
}  // namespace

TEST(live_pad_clause_allowlist_accepts_cooked_gameplay_and_rejects_cheats) {
    std::vector<std::string> rejected;
    int allowed = 0;
    for (const char* command : kCookedCommands)
        for (const auto& clause : split_clauses(command)) {
            if (live_pad_clause_allowed(clause)) ++allowed;
            else rejected.push_back(clause);
        }
    // Exactly the Back binding and the RightThumbstick debug chords are refused.
    const std::vector<std::string> expected_rejected = {
        "CheshireCatAppear", "TryToCancelMatinee", "togglephysicsmode",
        "On bA Bugit", "On cA togglephysicsmode", "On dA ToggleGhost", "On eA StatUnitAndStatFPS"};
    CHECK(rejected == expected_rejected);
    for (const auto& clause : rejected) std::printf("    rejected cooked clause: %s\n", clause.c_str());
    CHECK_EQ(allowed, 77);  // 84 cooked clauses on these 12 keys
    for (const char* clause :
         {"VorpalBladeFirePress", "OnRelease VorpalBladeFireRelease", "StartContextAction", "TriggerDodge true",
          "OnRelease TriggerDodge false", "ChangeCameraMode true", "TogglePOI false", "RangeWeaponFirePress",
          "OnRelease RangeWeaponFireRelease", "CycleFloatInputA", "OnRelease JumpButtonReleased", "Jump",
          "Button cA", "ChangeShrinkingMode", "OnRelease UnShrinking", "TriggerBlock true",
          "StartClockBombContextAction", "EnterFPSByRS", "TryToSwitchRangeWeapon true", "TriggerHysteria",
          "onrelease  unshrinking", "VORPALBLADEFIREPRESS"})
        CHECK(live_pad_clause_allowed(clause));
    for (const char* clause :
         {"togglephysicsmode", "TogglePhysicsMode", "OnRelease togglephysicsmode", "ghost", "fly", "walk",
          "slomo 5", "exit", "quit", "obj list", "mem", "set D3DRenderDevice bUsePostProcessEffects False",
          "viewmode wireframe", "shot", "quicksave", "quickload", "open Chapter1_L1_P", "disconnect", "god",
          "CheshireCatAppear", "TryToCancelMatinee", "On bA Bugit", "ToggleGhost", "Bugit",
          "StatUnitAndStatFPS", "CANCELALICEGAMEMATINEE 0.5", "ShowMenu", "ShowJournalMenu", "Pause",
          "CheatManager", "summon AliceGame.AlicePawn", "", "OnRelease", "   ", "OnRelease ghost",
          "StartContextActionX", "Jumpy"})
        CHECK(!live_pad_clause_allowed(clause));
}

TEST(live_pad_transcript_accepts_six_and_seven_columns) {
    std::vector<PadSample> rows;
    std::string why;
    CHECK(parse_pad_script("0.02 128 0 255 128 1\n"
                           "0.02 128 128 128 128 0 0x3\n"
                           "0.02 128 128 128 128 0 1024 # select\n"
                           "0.02 128 128 128 128 1 0X7FF\n"
                           "0.02 128 128 128 128 0 0\n",
                           &rows, &why));
    CHECK_EQ(rows.size(), size_t(5));
    CHECK_EQ(rows[0].buttons, 0u);
    CHECK(rows[0].context_down);
    CHECK_EQ(rows[1].buttons, uint32_t(kLivePadCross | kLivePadSquare));
    CHECK(!rows[1].context_down);
    CHECK_EQ(rows[2].buttons, uint32_t(kLivePadSelect));
    CHECK_EQ(rows[3].buttons, kLivePadAllButtons);
    CHECK(rows[3].context_down);
    CHECK_EQ(rows[4].buttons, 0u);
    for (auto text : {".02 128 0 128 128 0 0x800", ".02 128 0 128 128 0 2048", ".02 128 0 128 128 0 -1",
                      ".02 128 0 128 128 0 0x", ".02 128 0 128 128 0 0xZZ", ".02 128 0 128 128 0 3 4",
                      ".02 128 0 128 128 0 3x", ".02 128 0 128 128 0 1e3", ".02 128 0 128 128 0 4294967296"}) {
        CHECK(!parse_pad_script(text, &rows, &why));
        CHECK_EQ(rows.size(), size_t(5));
    }
}

// --- Edge state machine (synthetic world, no cooked bindings) ---------------

TEST(live_pad_edges_press_hold_release_and_ui_capture_reconcile) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    LocalPlayer player(*f.world, f.vm);
    CHECK(!player.apply_live_keys(kLivePadCross, true).accepted);
    CHECK_EQ(player.live_held_mask(), 0u);
    std::string why;
    CHECK(player.create(f.make("Engine.PlayerController"), &why));
    constexpr uint32_t X = kLivePadCross, L = kLivePadL, O = kLivePadCircle, T = kLivePadTriangle;

    // Cross was held before the controller existed: it needs a fresh press.
    auto r = player.apply_live_keys(X | L, true);
    CHECK(r.accepted && r.active);
    CHECK_EQ(r.pressed, L);
    CHECK_EQ(r.blocked, X);
    r = player.apply_live_keys(L, true);
    CHECK_EQ(r.blocked, 0u);
    r = player.apply_live_keys(X | L, true);
    CHECK_EQ(r.pressed, X);
    CHECK_EQ(r.released, 0u);
    CHECK_EQ(r.held, X | L);
    for (int i = 0; i < 10; ++i) {
        r = player.apply_live_keys(X | L, true);  // a hold never retriggers
        CHECK(r.pressed == 0 && r.released == 0 && r.held == (X | L));
    }
    r = player.apply_live_keys(L, true);
    CHECK_EQ(r.released, X);
    CHECK_EQ(r.held, L);

    // A capturing movie releases held keys and refuses new presses.
    auto& ui = f.world->ui().runtime();
    CHECK(ui.open(77, UiAsset::Dodge, true, true));
    CHECK(ui.captures());
    r = player.apply_live_keys(L | O, true);
    CHECK(r.accepted && !r.active);
    CHECK_EQ(r.released, L);
    CHECK_EQ(r.pressed, 0u);
    CHECK_EQ(r.held, 0u);
    CHECK_EQ(r.blocked, L | O);
    for (int i = 0; i < 5; ++i) {
        r = player.apply_live_keys(L | O | X, true);
        CHECK(r.pressed == 0 && r.released == 0 && r.held == 0);
    }
    CHECK(ui.close(77));
    CHECK(!ui.captures());
    // Still physically held after the movie: no ghost press.
    r = player.apply_live_keys(L | O | X, true);
    CHECK(r.active);
    CHECK_EQ(r.pressed, 0u);
    CHECK_EQ(r.blocked, L | O | X);
    r = player.apply_live_keys(O, true);  // L and X released: re-armed
    CHECK_EQ(r.pressed, 0u);
    CHECK_EQ(r.blocked, O);
    r = player.apply_live_keys(O | L, true);
    CHECK_EQ(r.pressed, L);
    r = player.apply_live_keys(0, true);
    CHECK_EQ(r.released, L);
    CHECK_EQ(r.blocked, 0u);
    r = player.apply_live_keys(O, true);
    CHECK_EQ(r.pressed, O);

    // Gameplay inactive (pause, menu tick) behaves like a capture.
    r = player.apply_live_keys(O, false);
    CHECK(!r.active);
    CHECK_EQ(r.released, O);
    CHECK_EQ(r.held, 0u);
    r = player.apply_live_keys(O, true);
    CHECK_EQ(r.pressed, 0u);
    r = player.apply_live_keys(0, true);
    r = player.apply_live_keys(T, true);
    CHECK_EQ(r.pressed, T);

    // Focus loss / reset: an explicit release, then a fresh press is required.
    player.release_live_keys();
    CHECK_EQ(player.live_held_mask(), 0u);
    r = player.apply_live_keys(T, true);
    CHECK_EQ(r.pressed, 0u);
    r = player.apply_live_keys(0, true);
    CHECK_EQ(r.blocked, 0u);
    r = player.apply_live_keys(T, true);
    CHECK_EQ(r.pressed, T);

    // Bits outside the mask (Back, Start, anything) are ignored.
    r = player.apply_live_keys(T | ~kLivePadAllButtons, true);
    CHECK(r.pressed == 0 && r.released == 0 && r.held == T);
    r = player.apply_live_keys(0, true);
    CHECK_EQ(r.released, T);
    CHECK_EQ(player.live_held_mask(), 0u);
}

// Square folds the legacy context_down into the live key: the legacy adapter
// (a direct StartContextAction event) must not also fire on the same press.
TEST(live_pad_square_does_not_double_dispatch_legacy_context) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    LocalPlayer player(*f.world, f.vm);
    std::string why;
    CHECK(player.create(f.make("Engine.PlayerController"), &why));
    static int calls;
    calls = 0;
    f.vm.register_native("Engine.PlayerController.StartContextAction",
        [](Vm& vm, Frame& frame, Object*, uint8_t*) { vm.finish(frame); ++calls; });
    PadSample pad;
    pad.context_down = true;
    pad.buttons = kLivePadSquare;
    for (int i = 0; i < 5; ++i) player.apply_pad(pad);
    // No cooked XboxTypeS_X binding in the synthetic input: nothing dispatches,
    // and in particular not the legacy path.
    CHECK_EQ(calls, 0);
    CHECK_EQ(player.live_held_mask(), uint32_t(kLivePadSquare));
    pad.context_down = false;
    pad.buttons = 0;
    auto released = player.apply_pad(pad);
    CHECK(released.accepted && released.changed && !released.pressed && !released.dispatched);
    CHECK_EQ(player.live_held_mask(), 0u);
    // Back on the legacy path (no buttons, nothing held): exactly one press.
    pad.context_down = true;
    player.apply_pad(pad);
    player.apply_pad(pad);
    CHECK_EQ(calls, 1);
    // A legacy press still held when buttons appear is not delivered again.
    pad.buttons = kLivePadSquare;
    auto handed = player.apply_pad(pad);
    CHECK(!handed.changed && !handed.dispatched);
    CHECK_EQ(calls, 1);
    pad.buttons = 0;
    pad.context_down = false;
    player.apply_pad(pad);
    // use_live_buttons keeps the live path even with an empty mask.
    player.use_live_buttons(true);
    pad.context_down = true;
    auto live = player.apply_pad(pad);
    CHECK(live.changed && live.pressed && !live.dispatched);
    CHECK_EQ(calls, 1);
}

// --- Real cooked W1 bindings -------------------------------------------------

TEST(live_pad_world_unload_clears_pressed_keys_and_rearms_replacement_player) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pc1 = f.make("Engine.PlayerController");
    LocalPlayer p1(*f.world, f.vm);
    std::string why;
    CHECK(p1.create(pc1, &why));
    Object* input1 = p1.player_input();
    CHECK(input1 != nullptr);
    CHECK(p1.player_camera() != nullptr);

    const uint32_t X = kLivePadCross, T = kLivePadTriangle;
    auto r = p1.apply_live_keys(X | T, true);
    CHECK_EQ(r.pressed, X | T);
    CHECK(input_key_is_down(input1, names().make("XboxTypeS_A")));
    CHECK(input_key_is_down(input1, names().make("XboxTypeS_LeftShoulder")));

    // Unload pc1 while input1 survives: reflected PressedKeys must clear and
    // a replacement LocalPlayer must require a physical release on its first
    // active sample.
    input1->outer = nullptr;  // keep PlayerInput alive while pc1 unloads
    ObjectSet removed{pc1};
    f.world->remove_level(removed);
    f.vm.unload_objects(removed);
    CHECK(p1.player_camera() == nullptr);
    CHECK(!input_key_is_down(input1, names().make("XboxTypeS_A")));
    CHECK(!input_key_is_down(input1, names().make("XboxTypeS_LeftShoulder")));

    Object* pc2 = f.make("Engine.PlayerController");
    LocalPlayer p2(*f.world, f.vm);
    CHECK(p2.create(pc2, &why));
    r = p2.apply_live_keys(X | T, true);
    CHECK_EQ(r.pressed, 0u);
    CHECK_EQ(r.blocked, X | T);
    r = p2.apply_live_keys(T, true);  // X released, T still held
    CHECK_EQ(r.pressed, 0u);
    CHECK_EQ(r.blocked, T);
    r = p2.apply_live_keys(X | T, true);  // fresh X fires, T stays blocked
    CHECK_EQ(r.pressed, X);
    CHECK_EQ(r.blocked, T);
}

#if !defined(__vita__) && !defined(_WIN32)
namespace {

class LiveHost : public ScenarioHost {
public:
    double now_ms() override { return 0; }
    bool file_exists(const std::string& p) override {
        FILE* f = std::fopen(p.c_str(), "rb");
        if (!f) return false;
        std::fclose(f);
        return true;
    }
    std::unique_ptr<Package> load_package(const std::string& p, bool, std::string* e) override {
        return Package::load_file(p, e);
    }
    void log(const std::string&) override {}
    void error(const std::string& text) override { std::printf("    %s\n", text.c_str()); }
};

bool w1_options(ScenarioOptions* opt) {
    const char* packages = std::getenv("AMR_W1_FIGHT_PACKAGES");
    const char* coalesced = std::getenv("AMR_W1_COALESCED");
    if (!packages || !coalesced) {
        amrtest::skip("AMR_W1_FIGHT_PACKAGES and AMR_W1_COALESCED are not configured");
        return false;
    }
    opt->package_dir = packages;
    opt->coalesced = coalesced;
    opt->levels = {"Chapter1_W1_P"};
    opt->start = "w1_blade_approach";
    opt->collision_cooked_flags = true;
    if (const char* collision = std::getenv("AMR_W1_COOKED_COLLISION_CACHE")) {
        opt->level_collision = 2;
        opt->level_collision_cache_dir = collision;
    }
    return true;
}

// Runs `body` in a child: full worlds keep process-lifetime native registries.
int forked(int (*body)()) {
    std::fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        amrtest::g_failures = 0;  // the child reports only its own checks
        const int rc = body();
        std::fflush(stdout);
        _exit(rc);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 99;
}

constexpr int kSkip = 77;

// Rows of PlayerInput.Bindings named `from` take name `to`.
int rename_binding(Object* input, const char* from, const char* to) {
    auto* prop = input && input->cls ? input->cls->find_prop(names().make("Bindings")) : nullptr;
    auto* inner = prop_inner(prop);
    auto* type = prop_struct_type(inner);
    auto* name = type ? type->find_prop(names().make("Name")) : nullptr;
    if (!prop || !name) return 0;
    auto& rows = *reinterpret_cast<ScriptArray*>(input->props + prop->offset);
    const Name old_name = names().make(from), new_name = names().make(to);
    int renamed = 0;
    for (int i = 0; i < rows.num; ++i) {
        auto* data = static_cast<uint8_t*>(rows.data) + size_t(i) * prop_element_stride(inner);
        Name bound;
        std::memcpy(&bound, data + name->offset, sizeof bound);
        if (bound != old_name) continue;
        std::memcpy(data + name->offset, &new_name, sizeof new_name);
        ++renamed;
    }
    return renamed;
}

struct Step {
    int from, to;  // frames [from, to) the mask is held
    uint32_t mask;
};

// Free W1 gameplay from w1_blade_approach, every button through the cooked
// bindings: Jump + held Float, three Vorpal taps, held lock-on with a tap, a
// dodge, held Shrink, then a capturing movie over a held lock-on.
int w1_buttons_body() {
    LiveHost host;
    ScenarioOptions opt;
    if (!w1_options(&opt)) return kSkip;
    opt.ticks = 330;
    opt.live_pad = true;  // the Vita live configuration: cooked camera natives
    const Step steps[] = {
        {30, 75, kLivePadCross},
        {100, 103, kLivePadSquare}, {114, 117, kLivePadSquare}, {128, 131, kLivePadSquare},
        {150, 200, kLivePadL}, {170, 173, kLivePadSquare},
        {215, 218, kLivePadCircle},
        {240, 270, kLivePadTriangle},
        {285, 315, kLivePadL},
    };
    const Name a = names().make("XboxTypeS_A"), lt = names().make("XboxTypeS_LeftTrigger"),
               ls = names().make("XboxTypeS_LeftShoulder");
    uint32_t pressed = 0, released = 0, handled = 0;
    int rejected = 0, context_presses = 0, context_ok = 0, falling = 0, a_level = 0, shrink_level = 0;
    int capture_frames = 0, held_during_capture = 0, lt_after_capture = 0, stuck = 0;
    bool capture_released = false;
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        *dt = 1.f / 30.f;
        if (f.frame == 0) {
            PadSample neutral;  // starts the live camera, as the first Vita pad sample does
            neutral.dt = *dt;
            f.player->apply_pad(neutral);
        }
        uint32_t mask = 0;
        for (const auto& s : steps)
            if (f.frame >= s.from && f.frame < s.to) mask |= s.mask;
        auto& ui = f.world->ui().runtime();
        // Frames 295..300: a capturing movie opens over a held lock-on.
        if (f.frame == 295) CHECK(ui.open(0xF00D, UiAsset::Dodge, true, true));
        if (f.frame == 301) CHECK(ui.close(0xF00D));
        const auto r = f.player->apply_live_keys(mask, f.gameplay_tick);
        CHECK(r.accepted);
        pressed |= r.pressed;
        released |= r.released;
        handled |= r.handled;
        rejected += r.rejected_clauses;
        if (r.context.changed && r.context.pressed) {
            ++context_presses;
            context_ok += r.context.dispatched && r.context.script_ok;
        }
        if (f.frame >= 295 && f.frame <= 300) {
            ++capture_frames;
            if (f.frame == 295) capture_released = (r.released & kLivePadL) && !r.active;
            held_during_capture += f.player->live_held_mask() != 0;
        }
        Object* input = f.player->player_input();
        if (f.frame > 300) lt_after_capture += input_key_is_down(input, lt);
        if (f.frame >= 31 && f.frame < 75) a_level += input_key_is_down(input, a);
        if (f.frame >= 241 && f.frame < 270) shrink_level += input_key_is_down(input, ls);
        if (f.frame >= 76 && f.frame < 100) stuck += input_key_is_down(input, a);
        if (f.frame >= 271 && f.frame < 285) stuck += input_key_is_down(input, ls);
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        if (f.frame >= 30 && f.frame < 75 && f.world->get_byte(f.game->pawn, "Physics") == 2) ++falling;
        return true;
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host, opt, &stats), 0);
    std::printf("    w1 live keys: ticks %d pressed 0x%x released 0x%x handled 0x%x rejected %d context %d/%d "
                "falling %d A-level %d shrink-level %d stuck %d capture %d/%d held %d LT-after %d errors %zu\n",
                stats.ticks_done, pressed, released, handled, rejected, context_ok, context_presses, falling,
                a_level, shrink_level, stuck, capture_released, capture_frames, held_during_capture,
                lt_after_capture, stats.script_error_groups);
    CHECK_EQ(stats.ticks_done, opt.ticks);
    CHECK_EQ(stats.script_error_groups, size_t(0));
    const uint32_t used = kLivePadCross | kLivePadSquare | kLivePadL | kLivePadCircle | kLivePadTriangle;
    CHECK_EQ(pressed, used);
    CHECK_EQ(released, used);
    CHECK_EQ(handled, used);
    CHECK_EQ(rejected, 0);
    CHECK_EQ(context_presses, 4);  // one StartContextAction per Square press, never per held frame
    CHECK_EQ(context_ok, 4);
    CHECK(falling > 0);            // Jump left the ground
    CHECK_EQ(a_level, 44);         // PressedKeys holds XboxTypeS_A for the whole Float hold
    CHECK_EQ(shrink_level, 29);    // and XboxTypeS_LeftShoulder for the whole Shrink hold
    CHECK_EQ(stuck, 0);            // and drops both on release
    CHECK(capture_released);
    CHECK_EQ(held_during_capture, 0);
    CHECK_EQ(lt_after_capture, 0); // still physically held after the capture: no ghost press
    return amrtest::g_failures ? 1 : 0;
}

// The accepted W1 combat tape (tests/replays/w1-shell-wave2-natural.input),
// once as the autopilot runs it and once with its lockon/vorpal ranges held as
// L/Square through apply_live_keys (the cooked XboxTypeS_LeftTrigger and
// XboxTypeS_X bindings) instead of the direct ChangeCameraMode/VorpalBladeFire
// events. Each child reports a per-frame pawn digest and the breakables it hid.
bool g_tape_live = false;
int g_tape_fd = -1;

uint64_t fnv(uint64_t h, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) h = (h ^ bytes[i]) * 1099511628211ull;
    return h;
}

int w1_tape_body() {
    LiveHost host;
    ScenarioOptions opt;
    if (!w1_options(&opt)) return kSkip;
    std::string text;
    {
        FILE* file = std::fopen(AMR_SOURCE_DIR "/tests/replays/w1-shell-wave2-natural.input", "rb");
        CHECK(file != nullptr);
        if (!file) return 1;
        char buffer[4096];
        for (size_t n; (n = std::fread(buffer, 1, sizeof buffer, file)) > 0;) text.append(buffer, n);
        std::fclose(file);
    }
    std::vector<InputRange> ranges, live;
    std::string why;
    CHECK(parse_input_schedule(text, &ranges, &why));
    for (const auto& range : ranges) {
        if (g_tape_live && (range.button == InputButton::LockOn || range.button == InputButton::Vorpal))
            live.push_back(range);
        else
            opt.inputs.push_back(range);
    }
    opt.ticks = 1800;
    opt.live_pad = true;  // cooked ability-camera natives, as on Vita
    uint64_t digest = 1469598103934665603ull;
    uint32_t handled = 0;
    int rejected = 0, l_presses = 0, square_presses = 0, targeting = 0;
    std::unordered_set<Object*> hidden;
    std::string hid;
    Class* breakable = nullptr;
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        *dt = 1.f / 30.f;
        if (!g_tape_live) return true;
        uint32_t mask = 0;
        for (const auto& range : live)
            if (f.frame >= range.first && f.frame <= range.last)
                mask |= range.button == InputButton::LockOn ? kLivePadL : kLivePadSquare;
        const auto r = f.player->apply_live_keys(mask, f.gameplay_tick);
        handled |= r.handled;
        rejected += r.rejected_clauses;
        l_presses += (r.pressed & kLivePadL) != 0;
        square_presses += (r.pressed & kLivePadSquare) != 0;
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        auto& w = *f.world;
        targeting += w.get_bool(f.game->player_controller, "bTargetingModeActive");
        const Vec3 location = w.get_vec(f.game->pawn, "Location"), velocity = w.get_vec(f.game->pawn, "Velocity");
        const Rot3 rotation = w.get_rot(f.game->pawn, "Rotation");
        const Rot3 view = w.get_rot(f.game->player_controller, "Rotation");
        digest = fnv(digest, &location, sizeof location);
        digest = fnv(digest, &velocity, sizeof velocity);
        digest = fnv(digest, &rotation, sizeof rotation);
        digest = fnv(digest, &view, sizeof view);
        if (!breakable) breakable = w.linker().find_class("AliceGame.GameBreakableActor");
        if (breakable && f.frame >= 1500)
            for (Object* actor : w.actors()) {
                if (!actor->is_a(breakable) || !w.get_bool(actor, "bHidden") || !hidden.insert(actor).second) continue;
                if (f.frame > 1500) hid += " f" + std::to_string(f.frame) + ":" + names().str(actor->name);
            }
        return true;
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host, opt, &stats), 0);
    char line[512];
    std::snprintf(line, sizeof line, "%d %016llx %zu %d %d %u %d %d |%s", stats.ticks_done,
                  static_cast<unsigned long long>(digest), stats.script_error_groups, l_presses, square_presses,
                  handled, rejected, targeting, hid.c_str());
    if (g_tape_fd >= 0 && write(g_tape_fd, line, std::strlen(line)) < 0) return 1;
    return amrtest::g_failures ? 1 : 0;
}

std::string run_tape(bool live, int* rc) {
    int fds[2];
    if (pipe(fds)) return {};
    g_tape_fd = fds[1];
    g_tape_live = live;
    *rc = forked(w1_tape_body);
    close(fds[1]);
    g_tape_fd = -1;
    std::string out;
    char buffer[512];
    for (ssize_t n; (n = read(fds[0], buffer, sizeof buffer)) > 0;) out.append(buffer, size_t(n));
    close(fds[0]);
    return out;
}

// The cooked XboxTypeS_Back command moved onto DPad_Up: the live path refuses
// every clause and dispatches nothing; the legacy adapter would run them all.
int w1_back_body() {
    LiveHost host;
    ScenarioOptions opt;
    if (!w1_options(&opt)) return kSkip;
    opt.ticks = 40;
    opt.live_pad = true;
    uint32_t handled = 0;
    int rejected = 0, renamed = 0, unbound = 0;
    size_t errors_before_legacy = 99;
    bool legacy_handled = false;
    uint64_t live_rejected_vm_calls = 0;
    bool matinee_armed = false;
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        *dt = 1.f / 30.f;
        Object* input = f.player->player_input();
        if (f.frame == 10) {
            // Retire DPad_Up's own rows first; the last Back row then wins.
            unbound = rename_binding(input, "XboxTypeS_DPad_Up", "AmrUnbound");
            renamed = rename_binding(input, "XboxTypeS_Back", "XboxTypeS_DPad_Up");
            // Populate CheatManager.CurrentMatinee and toggle bCinematicMode to
            // prove the live filtered path never touches CheatManager and never
            // fires notifyInputKey on a binding whose clauses are all rejected.
            Object* cheats = f.world->get_object(f.game->player_controller, "CheatManager");
            if (!cheats) {
                if (Class* cc = f.world->linker().find_class("AliceGame.AliceCheatManager")) {
                    cheats = f.world->new_subobject(cc, f.game->player_controller);
                    f.world->set_object(f.game->player_controller, "CheatManager", cheats);
                }
            }
            if (cheats) {
                f.world->set_object(cheats, "CurrentMatinee", f.game->pawn);
                matinee_armed = f.world->get_object(cheats, "CurrentMatinee") == f.game->pawn;
            }
            f.world->set_bool(f.game->player_controller, "bCinematicMode", true);
        }
        const uint32_t mask = f.frame >= 12 && f.frame < 20 ? kLivePadDpadUp : 0;
        const uint64_t vm_before = f.world->vm().stats().calls;
        const auto r = f.player->apply_live_keys(mask, f.gameplay_tick);
        if (f.frame == 12) live_rejected_vm_calls = f.world->vm().stats().calls - vm_before;
        handled |= r.handled;
        rejected += r.rejected_clauses;
        if (f.frame == 39) {
            errors_before_legacy = f.world->event_errors().size();
            // Proof the refused clauses are live: the unfiltered adapter runs
            // them (TryToCancelMatinee then reports its unsupported console command).
            legacy_handled = f.player->input_key(names().make("XboxTypeS_DPad_Up"), InputKeyPhase::Pressed);
        }
        return true;
    };
    ScenarioStats stats;
    run_scenario(host, opt, &stats);
    std::printf("    w1 back: unbound %d moved %d rejected %d handled 0x%x errors before legacy %zu legacy %d\n",
                unbound, renamed, rejected, handled, errors_before_legacy, legacy_handled);
    CHECK_EQ(stats.ticks_done, opt.ticks);
    CHECK_EQ(unbound, 2);
    CHECK_EQ(renamed, 2);
    CHECK_EQ(rejected, 3);  // CheshireCatAppear, TryToCancelMatinee, togglephysicsmode
    CHECK_EQ(handled, 0u);
    CHECK(matinee_armed);
    CHECK_EQ(live_rejected_vm_calls, uint64_t(0));
    CHECK_EQ(errors_before_legacy, size_t(0));
    CHECK(legacy_handled);
    return amrtest::g_failures ? 1 : 0;
}

void run_forked(int (*body)(), const char* name) {
    const int rc = forked(body);
    if (rc == kSkip) return;
    if (rc) std::printf("    FAIL %s child exited %d\n", name, rc);
    CHECK_EQ(rc, 0);
}

}  // namespace

TEST(live_pad_w1_buttons_through_cooked_bindings_required_data) {
    run_forked(w1_buttons_body, "w1_buttons_body");
}

TEST(live_pad_w1_combat_tape_through_live_keys_required_data) {
    if (!std::getenv("AMR_W1_FIGHT_PACKAGES") || !std::getenv("AMR_W1_COALESCED")) {
        amrtest::skip("AMR_W1_FIGHT_PACKAGES and AMR_W1_COALESCED are not configured");
        return;
    }
    // The tape was recorded on the cooked collision of each level. On the global
    // one the lock-on finds nothing and no breakable is hit.
    if (!std::getenv("AMR_W1_COOKED_COLLISION_CACHE")) {
        amrtest::skip("AMR_W1_COOKED_COLLISION_CACHE is not configured");
        return;
    }
    int autopilot_rc = 0, live_rc = 0;
    const std::string autopilot = run_tape(false, &autopilot_rc);
    const std::string live = run_tape(true, &live_rc);
    std::printf("    autopilot: %s\n    live keys: %s\n", autopilot.c_str(), live.c_str());
    CHECK_EQ(autopilot_rc, 0);
    CHECK_EQ(live_rc, 0);
    struct Report {
        int ticks = 0, l = -1, square = -1, rejected = -1, targeting = -1;
        std::string digest, hid;
        size_t errors = 99;
        unsigned handled = 0;
    };
    const auto parse = [](const std::string& text) {
        Report r;
        const auto bar = text.find('|');
        std::istringstream in(text.substr(0, bar));
        in >> r.ticks >> r.digest >> r.errors >> r.l >> r.square >> r.handled >> r.rejected >> r.targeting;
        if (bar != std::string::npos) r.hid = text.substr(bar + 1);
        return r;
    };
    const Report a = parse(autopilot), b = parse(live);
    CHECK_EQ(a.ticks, 1800);
    CHECK_EQ(b.ticks, 1800);
    CHECK_EQ(a.errors, size_t(0));
    CHECK_EQ(b.errors, size_t(0));
    CHECK(!a.digest.empty() && a.digest == b.digest);  // identical pawn/view path on every frame
    CHECK(!a.hid.empty() && a.hid == b.hid);           // the same breakables broken on the same frames
    CHECK(b.hid.find("GameBreakableActor_4") != std::string::npos);
    CHECK(b.hid.find("GameBreakableActor_5") != std::string::npos);
    CHECK_EQ(a.targeting, b.targeting);
    CHECK(b.targeting > 0);
    CHECK_EQ(b.l, 3);       // lockon:1531, 1540 and 1545 before frame 1800
    CHECK_EQ(b.square, 4);  // vorpal:1602, 1742, 1756 and 1770
    CHECK_EQ(b.handled, unsigned(kLivePadL | kLivePadSquare));
    CHECK_EQ(b.rejected, 0);
}

TEST(live_pad_w1_back_binding_is_rejected_required_data) {
    run_forked(w1_back_body, "w1_back_body");
}
#endif
