// The columns behind the menus: the material M_MainMenuStick_01 of UI_Menus, which the scripts give to each panel with
// parameters of its own. Its graph is read here once, so that one small program draws it: `column_frame` gives the
// numbers of a frame, `column_pixel` is that program, written down for the host and for the bench.
#pragma once

namespace amr {
struct Object;
}

namespace amr::ui {

struct Column {  // the parameters of the material
    float width = 0, movement_offset = 0, movement = 0, left = 0, right = 0;
    float select_top = 0, select_bottom = 0, select_opacity = 0;
    float select[3] = {}, stick[3] = {};
};

// The numbers of the compiled program, which has no gamma step: what it gives is written as it is.
struct ColumnFrame {
    float timeline = 0;             // where to read the timeline, across and down
    float amount = 0;               // of its movement
    float left_edge = 0, right_edge = 0;
    float left_down = 0, right_down = 0;
    float top = 0, bottom = 0, rest = 0;  // the selected field
    float select[3] = {}, stick[3] = {};
};
ColumnFrame column_frame(const Column& column, float seconds);

// How far the edges are at this moment; `timeline` is the value of the texture.
float column_move(const ColumnFrame& frame, float timeline);
// Where the masks are read. The one of the shadow is read half a picture to the left of the right one.
void column_masks(const ColumnFrame& frame, float move, float u, float v, float* left, float* right);
void column_pixel(const ColumnFrame& frame, float v, float left, float right, float shadow, float* rgba);

// The four textures of the material, by the names of the package; null when one is not there.
struct ColumnMasks { const Object *timeline = nullptr, *left = nullptr, *right = nullptr, *shadow = nullptr; };
ColumnMasks column_textures(const Object* material);
// What shaders/ui_column_f.cg takes, as it is laid out there: the edges of the two masks with the movement in them and how far
// they went down, the selected field and the opacity of the whole menu, its colour and the one of the column.
struct ColumnUniforms { float edges[4], field[4], select[4], stick[4]; };
ColumnUniforms column_uniforms(const ColumnFrame& frame, float move);

}  // namespace amr::ui
