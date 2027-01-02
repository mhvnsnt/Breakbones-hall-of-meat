// The marks that shots leave on the walls, for the picture: core/me_decal_marks.h knows where they lie. One draw shows all
// that multiply the frame, and one draw each of those that add light, on glass.
// docs/engine/rule-bullet-marks.md
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "vita/scene_file.h"

namespace amr {
class World;
}

namespace amr::vita {

// A mark that adds light. The light goes with the angle of the eye, as Fresnel of the PC: (1 - normal * way) ^ power.
struct MarkShine {
    uint16_t first = 0, count = 0;
    float at[3]{}, normal[3]{}, power = 0;

    // For an eye at `eye`. Both sides of the pane are the same.
    float strength(const float eye[3]) const;
};

class MeMarkDraw {
public:
    // Corners of one picture, three a triangle. The newest marks come first when there are more.
    static constexpr size_t kCorners = 4096;
    static constexpr size_t kMaxShines = kCorners / 3;  // every visible mark has at least one triangle

    // Separate storage for the game thread and the renderer. Only prepare()
    // can allocate. Both lists have room for a full bank of triangles.
    class Shines {
    public:
        void prepare() { entries_.resize(kMaxShines); clear(); }
        void clear() { count_ = 0; }
        bool append(const MarkShine& one) {
            if (count_ == entries_.size()) return false;
            entries_[count_++] = one;
            return true;
        }
        size_t size() const { return count_; }
        bool empty() const { return !count_; }
        auto begin() const { return entries_.begin(); }
        auto end() const { return begin() + count_; }
    private:
        std::vector<MarkShine> entries_;
        size_t count_ = 0;
    };

    // marks.tsv: `sheet`, the cells of a row, 1 when it brightens; `shines`, the cells of a row of the other sheet and its
    // light; then the path of a material and its cell, and the power of one that shines.
    // False without it, with the reason. The cells go to the world.
    bool load(World& w, const std::string& dir, std::string& error);
    // On the game thread.
    void capture(const World& w);
    void hide() { hidden_ = true; }
    // On the thread that draws. Writes the bank only when it does not hold these marks yet. The number of corners.
    size_t write(unsigned bank, SceneVertex* out);

    bool brightens() const { return brightens_; }
    float shine_gain() const { return shine_gain_; }  // 0 without a sheet of light
    size_t plain() const { return hidden_ ? 0 : plain_; }  // the corners that multiply; the shining ones follow
    const Shines& shines() const { return shines_; }
    size_t corners() const { return hidden_ ? 0 : corners_; }
    size_t left_out() const { return left_out_; }  // marks without room

private:
    static constexpr int32_t kShines = 1 << 16;  // added to the cell of a picture on the sheet of light
    std::vector<SceneVertex> now_;
    size_t corners_ = 0;
    Shines shines_;
    std::vector<float> powers_;
    size_t plain_ = 0;
    float shine_gain_ = 0;
    size_t left_out_ = 0;
    uint32_t revision_ = 0, serial_ = 1, bank_serial_[2]{};
    int across_ = 1, shine_across_ = 1;
    bool brightens_ = false, hidden_ = true;
};

}  // namespace amr::vita
