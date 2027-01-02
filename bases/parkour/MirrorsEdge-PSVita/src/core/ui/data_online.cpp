// The online services and the save of the PC, as far as the menus need them.
// Tp.TpSystem and what it holds run their own scripts. What is behind them on the PC, a network and an account,
// does not exist here: every question about it gets the answer of a player with a profile and no account.
// Ts.TsSystem keeps the profile. The PC writes it into its save container, ours goes to settings.sav, and what
// profile.sav has a place for (docs/ME_SAVE_UX.md) stays there, so an older save keeps its values.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "core/vm.h"
#include "core/world.h"
#include "core/me_campaign.h"
#include "core/me_save.h"
#include "core/me_world.h"
#include "core/ui/data.h"

namespace amr::ui {
namespace {

// Ts.TsSystem.ETsResult, as far as the scripts look at it: nothing but success is told apart.
enum Result : uint8_t { Success, Failure };
// Engine.OnlineProfileSettings.EOnlineProfileAsyncState
enum Async : uint8_t { Idle, Reading, Writing };

struct Save {
    Runtime* runtime = nullptr;
    MeProfile* profile = nullptr;
    std::string dir;
    bool story = false;       // the profile named a place to go on, when it was last read or written
    bool settings_read_failed = false;
    Object* files = nullptr;  // the Ts.TsSystem that the scripts chose (020553d0)
};
Save& save() {
    static Save one;
    return one;
}

// ---- the values that both files hold ----

enum Setting : int32_t {
    InvertY = 251, Reticule = 257, MasterVolume = 300, Sensitivity = 400, LastSavedMap = 900,
    LastSavedCheckpoint = 901, Subtitles = 1000, LevelsOpen = 1001,
};

// TdPlayerInput.SetRangedSensitivityMultiplier: Lerp(MinSensitivityMultiplier, MaxSensitivityMultiplier, value / 10).
// Ours is a factor of the usual speed, which is the one of the default value.
float look_of(World& world, float value, float usual) {
    const auto* type = world.linker().find_class("TdGame.TdPlayerInput");
    if (!type || !type->cdo) return 1.f;
    const float low = apt::property(type->cdo, "MinSensitivityMultiplier").as<float>(PropKind::Float);
    const float high = apt::property(type->cdo, "MaxSensitivityMultiplier").as<float>(PropKind::Float);
    auto speed = [&](float v) { return low + (high - low) * (v / 10.f); };
    return speed(usual) > 0.f ? speed(value) / speed(usual) : 1.f;
}
// The default of a setting, whatever the profile holds now.
float usual(const Object* profile, int32_t id) {
    float value = 0.f;
    setting_default(profile, id, value);
    return value;
}

// The place of a checkpoint in the story: the chapter, then the row of the checkpoint. -1 when it is none.
// A chapter that was reached and not yet played has no checkpoint in profile.sav: its first one.
int32_t place_in_story(MeChapter chapter, std::string& checkpoint) {
    const auto* spec = campaign::chapter_for_id(me_chapter_id(chapter));
    if (spec && checkpoint.empty() && chapter != MeChapter::SP00) checkpoint = spec->default_checkpoint;
    const auto* at = spec ? spec->checkpoint(checkpoint) : nullptr;
    return at ? int32_t(chapter) * 1000 + int32_t(at - spec->checkpoints.data()) : -1;
}
// The one that "continue" of the PC starts from, TdCheckpointManager.LastSavedMap and LastSavedCheckpoint.
int32_t place_in_story(const Object* profile, MeChapter& chapter, std::string& checkpoint) {
    std::string map;
    if (!setting_text(profile, LastSavedMap, map) || !setting_text(profile, LastSavedCheckpoint, checkpoint) ||
        checkpoint.empty()) return -1;
    const auto* spec = campaign::chapter_for_map(map);
    return spec && me_chapter_for_id(spec->id, chapter) ? place_in_story(chapter, checkpoint) : -1;
}

bool names_a_place(const Object* profile) {
    MeChapter chapter{};
    std::string checkpoint;
    return place_in_story(profile, chapter, checkpoint) >= 0;
}

// What profile.sav would say for this profile.
void to_file(World& world, const Object* profile, MeProfile& out) {
    float value = 0.f;
    if (setting_number(profile, InvertY, value)) out.invert_y = value == 1.f;
    if (setting_number(profile, Subtitles, value)) out.subtitles_enabled = value != 0.f;
    if (setting_number(profile, Reticule, value)) out.reticle = value != 0.f ? MeReticle::Dot : MeReticle::Off;
    if (setting_number(profile, MasterVolume, value)) out.audio_volume = uint8_t(std::min(10L, std::max(0L, std::lround(value))) * 10);
    if (setting_number(profile, Sensitivity, value)) {
        const float look = look_of(world, value, usual(profile, Sensitivity));
        out.look_sensitivity = std::min(2.f, std::max(.5f, std::round(look * 10.f) / 10.f));  // its steps
    }
    MeChapter chapter{};
    std::string checkpoint;
    if (place_in_story(profile, chapter, checkpoint) >= 0) out.current_chapter = chapter, out.last_checkpoint_name = checkpoint;
    else if (save().story) out.current_chapter = MeChapter::SP00, out.last_checkpoint_name.clear();  // TdCheckpointManager.ClearGameProgress
}

// profile.sav wins where it says something else than this profile: the other menus write only there.
void from_file(World& world, Object* profile, const MeProfile& file) {
    MeProfile now = file;
    to_file(world, profile, now);
    if (now.invert_y != file.invert_y) set_setting_number(profile, InvertY, file.invert_y ? 1.f : 0.f);
    if (now.subtitles_enabled != file.subtitles_enabled)
        set_setting_number(profile, Subtitles, file.subtitles_enabled ? 1.f : 0.f);
    if (now.reticle != file.reticle) set_setting_number(profile, Reticule, file.reticle == MeReticle::Dot ? 1.f : 0.f);
    if (now.audio_volume != file.audio_volume)
        set_setting_number(profile, MasterVolume, float((file.audio_volume + 5) / 10));
    if (now.look_sensitivity != file.look_sensitivity) {
        const float middle = usual(profile, Sensitivity);
        float low = 0.f, high = 0.f, best = middle;
        if (setting_limits(profile, Sensitivity, low, high)) {
            for (float v = low; v <= high; v += 1.f)
                if (std::fabs(look_of(world, v, middle) - file.look_sensitivity) <
                    std::fabs(look_of(world, best, middle) - file.look_sensitivity)) best = v;
            set_setting_number(profile, Sensitivity, best);
        }
    }
    // Our other menus write each checkpoint that is played, those of the PC only the furthest one: the furthest wins.
    MeChapter chapter{};
    std::string checkpoint;
    std::string played_to = file.last_checkpoint_name;
    if (place_in_story(file.current_chapter, played_to) > place_in_story(profile, chapter, checkpoint)) {
        set_setting_text(profile, LastSavedMap, campaign::chapter_for_id(me_chapter_id(file.current_chapter))->persistent);
        set_setting_text(profile, LastSavedCheckpoint, played_to);
    }
    // A chapter that was reached is open, and so are those before it: bit n is row n of the maps
    // (TdProfileSettings.UnlockLevel), the order of kMeChapterIds.
    float open = 0.f;
    setting_number(profile, LevelsOpen, open);
    int32_t bits = int32_t(open);
    // A save that never played opens nothing, as a fresh profile of the PC: New game opens the first map.
    const bool played = file.current_chapter != MeChapter::SP00 || !file.last_checkpoint_name.empty() ||
                        file.sp00_completed || file.total_play_seconds != 0;
    if (played)
        for (int32_t i = 0; i <= int32_t(file.current_chapter); ++i) bits |= 1 << i;
    if (file.sp00_completed) bits |= 1 << int32_t(MeChapter::SP01);
    if (bits != int32_t(open)) set_setting_number(profile, LevelsOpen, float(bits));
}

// ---- Ts.TsSystem ----

struct Service {
    Runtime& rt;
    Object* self;
    bool ready() const { return rt.world.get_bool(self, "SystemReady") && !rt.world.get_bool(self, "bNoSaving"); }
    Object* cache() const { return rt.world.get_object(self, "CachedProfile"); }

    // vf_0F8 with a delegate that is cleared after it.
    void done(const char* name, uint8_t result) const {
        const std::string property = std::string("__") + name + "__Delegate";
        rt.delegate(self, name, {result});
        const ScriptDelegate none;
        std::memcpy(slot(self, property.c_str()), &none, sizeof none);
    }

    // 01199fe0
    void read(uint8_t player, Object* profile) const {
        if (!cache() || *slot(self, "CachedProfileUserNum") != player) {
            auto* fresh = rt.vm.new_object(profile->cls, self, profile->cls->name);
            rt.world.set_object(self, "CachedProfile", fresh);
            profile_defaults(rt.world, fresh);
            *slot(self, "CachedProfileUserNum") = player;
        }
        std::vector<uint8_t> content;
        std::string error;
        const auto file = ready() && save().profile ? load_me_settings(save().dir, content, error) : MeSettingsFile::None;
        if (!ready() || !save().profile) {
            copy_settings(cache(), profile);
            return done("OnReadProfileSettingsComplete", Success);
        }
        *slot(profile, "AsyncState") = Reading;
        uint8_t result = Success;
        profile_defaults(rt.world, profile);
        if (file == MeSettingsFile::Good && !put_settings(profile, content)) result = Failure;
        save().settings_read_failed = file == MeSettingsFile::ReadError;
        if (save().settings_read_failed || file == MeSettingsFile::Bad) result = Failure;
        if (result == Failure) {
            rt.vm.log().push_back(std::string(save().settings_read_failed ? "settings.sav: ReadError " : "settings.sav: ") +
                                  (error.empty() ? std::string("content") : error));
            profile_defaults(rt.world, profile);
        }
        from_file(rt.world, profile, *save().profile);
        save().story = names_a_place(profile);
        settings_of_console(profile);
        copy_settings(profile, cache());
        *slot(profile, "AsyncState") = Idle;
        done("OnReadProfileSettingsComplete", result);
    }

    // 0119a2b0
    void write(Object* profile) const {
        if (ready() && save().profile) {
            *slot(profile, "AsyncState") = Writing;
            append_settings_version(profile);
            auto content = take_settings(profile);
            set_settings_language(content, save().profile->chosen_language);
            set_settings_updates(content, save().profile->check_updates);
            // Never replace settings we could not read with defaults. The
            // profile remains independent until the next successful read.
            if (!save().settings_read_failed) save_me_settings_later(save().dir, content);
            to_file(rt.world, profile, *save().profile);
            save().story = names_a_place(profile);
            save_me_profile_later(save().dir, *save().profile);
            *slot(profile, "AsyncState") = Idle;
        }
        if (cache()) copy_settings(profile, cache());
        done("OnWriteProfileSettingsComplete", Success);
    }
};

#define NEVER                 \
    (void)self;               \
    (void)result;             \
    if (!save().runtime) vm.fail(&f, "no interface runtime")

template <class T> T take(Vm& vm, Frame& f) {  // any argument, by its bytes
    alignas(16) uint8_t room[256] = {};
    T value;
    std::memcpy(&value, vm.get_ref(f, room), sizeof value);
    return value;
}
void answer(uint8_t* result, bool yes) {
    const uint32_t value = yes;
    if (result) std::memcpy(result, &value, sizeof value);
}

// 0x01198c50
void ReadProfile(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    const auto player = take<uint8_t>(vm, f);
    auto* profile = take<Object*>(vm, f);
    vm.finish(f);
    if (profile) Service{*save().runtime, self}.read(player, profile);
    answer(result, profile != nullptr);
}
// 0x01198b80
void WriteProfile(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    take<uint8_t>(vm, f);
    auto* profile = take<Object*>(vm, f);
    vm.finish(f);
    if (profile) Service{*save().runtime, self}.write(profile);
    answer(result, true);
}
// 0119a550: what went wrong last, for the message of the first page. Ours never fails there
void GetLastError(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    ScriptArray text;
    auto* to = vm.get_ref(f, reinterpret_cast<uint8_t*>(&text));
    vm.finish(f);
    ScriptArray value;
    std::memcpy(&value, to, sizeof value);
    str_set(value, "");
    std::memcpy(to, &value, sizeof value);
    if (result) *result = Success;
}
// 0x01198d20, 011999f0
void CopyProfile(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    auto* from = take<Object*>(vm, f);
    auto* to = take<Object*>(vm, f);
    vm.finish(f);
    if (from && to) copy_settings(from, to);
}
// 0x011987f0, 011985b0
void ClearCache(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.finish(f);
    vm.world->set_object(self, "CachedProfile", nullptr);
}
// 0x01198830, 01199650
void NoSaving(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.get_bool(f);
    vm.finish(f);
    vm.world->set_bool(self, "bNoSaving", true);
}
// 0119b580. The card is there from the start, and each file is checked when it is read.
// 0x01198930
void InitializeToC(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    const auto player = take<uint8_t>(vm, f);
    vm.get_bool(f);
    const auto complete = take<ScriptDelegate>(vm, f);
    vm.finish(f);
    std::memcpy(slot(self, "__OnInitializeComplete__Delegate"), &complete, sizeof complete);
    vm.world->set_bool(self, "bNoSaving", false);
    *slot(self, "ActiveControllerId") = player;
    vm.world->set_bool(self, "SystemReady", true);  // 011995c0
    Service{*save().runtime, self}.done("OnInitializeComplete", Success);
}
// 0x011988f0
void CheckStorage(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.finish(f);
    answer(result, true);
}
// Only the ghosts of the time trials go this way.
// 0x01198a10
void ReadSaveData(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    take<uint8_t>(vm, f);
    vm.get_int(f);
    const auto complete = take<ScriptDelegate>(vm, f);
    vm.finish(f);
    std::memcpy(slot(self, "__OnReadDataComplete__Delegate"), &complete, sizeof complete);
    Service{*save().runtime, self}.done("OnReadDataComplete", Failure);
}

// 01198690
void SetFiles(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    save().files = vm.get_object(f);
    vm.finish(f);
    if (vm.me_state) vm.me_state->ts_system = save().files;
}
// 01198700
void GetFiles(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.finish(f);
    if (result) std::memcpy(result, &save().files, sizeof(Object*));
}

// ---- Tp ----

void Services(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.finish(f);
    auto* service = vm.world->get_object(vm.world->game_engine(), "OnlineSubsystem");
    if (result) std::memcpy(result, &service, sizeof service);
}

// 0x00adb4c0, 0x01198740, 0x011988b0
void Nothing(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.finish(f);
}
// 0x01199730
void No(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.finish(f);
    answer(result, false);
}
void NoForPlayer(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    take<uint8_t>(vm, f);
    vm.finish(f);
    answer(result, false);
}
// 0x011cdb10: every pad has the profile of this machine, with an account or without
void SignedIn(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    take<uint8_t>(vm, f);
    vm.finish(f);
    answer(result, true);
}
// 0x01199590
void TickNothing(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.get_float(f);
    vm.finish(f);
}
void ForgetInt(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.get_int(f);
    vm.finish(f);
}
void ForgetByte(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    take<uint8_t>(vm, f);
    vm.finish(f);
}
void ForgetReference(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    take<uint8_t>(vm, f);
    vm.finish(f);
}
void NoLogin(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    NEVER;
    vm.get_bool(f);
    vm.finish(f);
    answer(result, false);
}

}  // namespace

void set_save(Runtime& rt, MeProfile* profile, const std::string& dir) {
    save().runtime = &rt;
    save().profile = profile;
    save().dir = dir;
    save().settings_read_failed = false;
}
void forget_save(Runtime& rt) {
    if (save().runtime == &rt) save() = {};
}

bool start_online(Runtime& rt, std::string* error) {
    if (!save().runtime) save().runtime = &rt;
    auto* engine = rt.world.game_engine();
    if (!engine || rt.world.get_object(engine, "OnlineSubsystem")) return engine != nullptr;
    // DefaultEngine.ini: DefaultOnlineSubsystemName=Tp.TpSystem.
    auto* service = make(rt, "Tp.TpSystem", engine);
    if (!service) {
        if (error) *error = "interface: no class Tp.TpSystem";
        return false;
    }
    rt.world.set_object(engine, "OnlineSubsystem", service);
    // What the script Tp.TpSystem.Init does, without the first half: twelve native classes that talk to the
    // servers, and the games, groups and files that only those serve.
    auto part = [&](const char* property, const char* type, const char* setter) {
        auto* one = make(rt, type, service);
        if (!one) return;
        rt.world.set_object(service, property, one);
        auto pass = [&](Object* to, const char* function, Object* value) {
            rt.world.event_parms(to, function, [&](Function* fn, uint8_t* parms) {
                if (!fn->own_props.empty() && fn->own_props[0]->pk == PropKind::Object)
                    std::memcpy(parms + fn->own_props[0]->offset, &value, sizeof value);
            });
        };
        pass(one, "Initialize", service);
        if (setter) pass(service, setter, one);
    };
    part("UoSystem", "Tp.TpUoSystem", "SetSystemInterface");
    // 0x011cecd0 reads four pads on each tick. The first one of the console is always there: the bar of the buttons has
    // no red band then, and the pages show their keys for a pad.
    if (auto* pads = rt.world.get_object(service, "UoSystem"))
        if (const auto mask = apt::property(pads, "LastInputDeviceConnectedMask"); mask.data) {
            const int32_t connected = 1;
            std::memcpy(const_cast<uint8_t*>(mask.data), &connected, sizeof connected);
        }
    part("UoPlayer", "Tp.TpUoPlayer", "SetPlayerInterface");
    part("UoPlayerEx", "Tp.TpUoPlayerEx", "SetPlayerInterfaceEx");
    part("UoStats", "Tp.TpUoStats", "SetStatsInterface");
    part("SaveSystem", "Ts.TsSystem", nullptr);
    save().files = rt.world.get_object(service, "SaveSystem");
    if (rt.vm.me_state) rt.vm.me_state->ts_system = save().files;
    if (auto* files = save().files) rt.world.set_bool(files, "SystemReady", true);
    return true;
}

void add_online(Runtime& rt) {
    static const struct { const char* name; NativeFn run; } natives[] = {
        {"Ts.TsSystem.ReadProfileSettings", ReadProfile}, {"Ts.TsSystem.WriteProfileSettings", WriteProfile},
        {"Ts.TsSystem.CopyProfileSettings", CopyProfile}, {"Ts.TsSystem.ClearCachedProfile", ClearCache},
        {"Ts.TsSystem.SetNoSaving", NoSaving}, {"Ts.TsSystem.InitializeToC", InitializeToC},
        {"Ts.TsSystem.CheckStorageDevice", CheckStorage}, {"Ts.TsSystem.ReadSaveData", ReadSaveData},
        {"Ts.TsSystem.GetLastError", GetLastError}, {"Ts.TsSystem.Initialize", Nothing}, {"Ts.TsSystem.DisableSystem", Nothing},
        {"Ts.TsSystem.ProcessTick", TickNothing}, {"Ts.TsSystem.HasPendingSaveTasks", No},
        {"Ts.TsSystem.SetTsSystem", SetFiles}, {"Ts.TsSystem.GetTsSystem", GetFiles},
        {"Engine.GameEngine.GetOnlineSubsystem", Services}, {"Tp.TpSystemBase.Get", Services},
        {"Tp.TpSystemBase.Initialize", ForgetReference}, {"Tp.TpSystemBase.End", Nothing},
        {"Tp.TpSystemBase.NpEventLoopControl", ForgetInt},
        {"Tp.TpSystemHandler.InitializeNative", Nothing}, {"Tp.TpSystemHandler.FinalizeNative", Nothing},
        {"Tp.TpUoPlayer.InitializeNative", Nothing}, {"Tp.TpUoPlayer.ProcessTick", TickNothing},
        {"Tp.TpUoPlayer.ShowLoginUI", NoLogin}, {"Tp.TpUoPlayer.ShowFriendsUI", NoForPlayer},
        {"Tp.TpUoPlayer.IsSignedIn", SignedIn}, {"Tp.TpUoPlayer.SetActiveControllerIdNative", ForgetByte},
        {"Tp.TpUoSystem.InitializeNative", Nothing}, {"Tp.TpUoSystem.HasLinkConnection", No},
        {"Tp.TpUoSystem.ProcessTick", TickNothing}, {"Tp.TpUoPlayerEx.ShowContentMarketplaceUI", NoForPlayer},
        {"Tp.TpConnection.IsAuthenticated", No}, {"Tp.TpConnection.IsConnected", No},
        {"Tp.TpConnection.IsLoggedIn", No}};
    for (const auto& native : natives) rt.vm.register_native(native.name, native.run);
}

}  // namespace amr::ui
