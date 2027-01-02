#pragma once

#include <array>
#include <unordered_map>
#include <unordered_set>

#include "ui_runtime.h"

namespace amr {

class World;
struct ConfigDb;
class ObjectSet;
struct Object;
struct Property;

enum class UiButton : uint8_t {
    Accept, Back, Start, Select, Left, Right, Up, Down,
    MoveLeft, MoveRight, MoveUp, MoveDown, CameraLeft, CameraRight, CameraUp, CameraDown,
    LeftShoulder, RightShoulder, LeftTrigger, RightTrigger, Top, LeftFace, Count
};
constexpr uint32_t ui_button(UiButton button) { return 1u << unsigned(button); }

// World-owned bridge. Object pointers are used for lookup only. The tape
// records a movie's stable ID and never hashes a pointer.
class UiBridge {
public:
    explicit UiBridge(World& world);
    UiRuntime& runtime() { return runtime_; }
    const UiRuntime& runtime() const { return runtime_; }
    bool open(Object* movie, bool start_paused);
    bool close(Object* movie);
    void focus(Object* movie, bool focused, bool capture);
    void pause(Object* movie, bool paused);
    bool invoke(Object* movie, std::string_view method, const UiValue& arg = {},
                const UiValue& second = {});
    bool movie_command(Object* movie, const char* command, std::string argument = {});
    bool set_variable(Object* movie, std::string_view name, int32_t value);
    Object* focused() const;
    void remove(const ObjectSet& removed);
    void configure(const ConfigDb& config);
    void set_buttons(uint32_t held) { buttons_ = held; }
    void tick();
    bool has_journal() const;
    // Cooked Kismet HUD tutorial state, independent of focused GFx lessons.
    void set_timed_kismet_text(uint8_t kind, std::string text, float duration);
    const std::string& kismet_chapter_card() const { return kismet_chapter_card_; }
    void set_kismet_tutorial(const char* key) { kismet_tutorial_ = key; tutorial_expiry_ = 0; }
    const std::string& kismet_tutorial() const { return kismet_tutorial_; }
    void request_title_new_game() { title_new_game_ = true; }
    void request_title_continue() { title_continue_ = true; }
    bool title_continue() const { return title_continue_; }
    bool title_new_game() const { return title_new_game_; }
    const std::string& language() const { return language_; }

private:
    UiValue dispatch(UiMovie id, UiChannel channel, const char* name,
                     std::initializer_list<UiValue> args);
    UiMovie find(Object* movie) const;
    Object* movie(UiMovie id) const;

    World& world_;
    UiRuntime runtime_;
    std::unordered_map<Object*, UiMovie> ids_;
    std::vector<Object*> objects_{nullptr};
    std::array<int, unsigned(UiButton::Count)> keymap_{{
        13, 27, 8, 36, 65, 68, 87, 83, 37, 39, 38, 40, 70, 72, 84, 71, 81, 69, 75, 76, 73, 74
    }};
    uint32_t buttons_ = 0, previous_buttons_ = 0;
    std::string language_ = "INT";
    std::string kismet_tutorial_, kismet_chapter_card_;
    double tutorial_expiry_ = 0, chapter_card_expiry_ = 0;
    bool title_new_game_ = false;
    bool title_continue_ = false;
};

// A script-side GFxMoviePlayer (with MovieInfo), as opposed to a SwfMovie.
bool ui_movie_player(World& world, Object* movie);
UiAsset ui_movie_asset(World& world, Object* movie);
UiValue ui_argument(const Property* array_property, const uint8_t* array, int index = 0);

} // namespace amr
