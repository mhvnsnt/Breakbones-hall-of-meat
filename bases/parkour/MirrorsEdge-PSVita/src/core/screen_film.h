// A film on a surface of a level: a television, a computer. BC1 pictures in the order of the GPU, each with only the
// blocks that change, in an LZ4 block. docs/engine/rule-films-on-surfaces.md
//
//   header, path of the TextureMovie, uint32 offset of each picture and of the end, then the pictures.
//   A picture, unpacked: one bit for each block that changes, then the new blocks. The first one has all blocks, so a
//   film that turns goes back to it from any place.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace amr {

struct ScreenFilmHeader {
    char magic[4] = {'M', 'S', 'F', '1'};
    uint16_t width = 0, height = 0;
    uint32_t pictures = 0;
    float rate = 0;       // pictures each second
    uint32_t flags = 0;
    uint32_t packed = 0;  // the largest picture in the file
    uint32_t path = 0;    // bytes of the name that follows
    uint32_t reserved = 0;
    size_t blocks() const { return size_t(width / 4) * (height / 4); }
    size_t bytes() const { return blocks() * 8; }          // of a picture on the GPU
    size_t mask() const { return (blocks() + 7) / 8; }
};
static_assert(sizeof(ScreenFilmHeader) == 32, "MSF1 header");
constexpr uint32_t kScreenFilmLoops = 1, kScreenFilmStarts = 2;  // Looping and AutoPlay of the TextureMovie
// The blocks are in rows, for a film that the processor draws over the whole screen: any size in steps of 4. The reader
// then keeps no picture, only what changed: docs/engine/rule-films-while-loading.md
constexpr uint32_t kScreenFilmRows = 4;

class ScreenFilm {
public:
    ScreenFilm() = default;
    ScreenFilm(const ScreenFilm&) = delete;
    ScreenFilm& operator=(const ScreenFilm&) = delete;
    ~ScreenFilm() { close(); }

    bool open(const std::string& path, std::string& why);
    void close();
    // Reads the next picture, or the first one after the last. False: the file is damaged or the card is gone.
    bool next(std::string& why);
    void rewind() { at_ = 0; }
    bool last() const { return at_ == header_.pictures; }  // the picture shown is the last one

    const ScreenFilmHeader& header() const { return header_; }
    const std::string& movie() const { return movie_; }  // "M_LCDScreens.CityEye.TM_CityEye_Widescreen_01"
    const std::vector<uint8_t>& picture() const { return picture_; }
    // Of a film in rows: the blocks that the last next() changed, as A8B8G8R8 pixels. `stride` counts pixels.
    // `ink` stays over them.
    void draw(uint32_t* pixels, size_t stride, const class ScreenInk* ink = nullptr) const;
    size_t memory() const { return picture_.size() + packed_.size() + raw_.size() + offsets_.size() * 4; }

private:
    std::FILE* file_ = nullptr;
    ScreenFilmHeader header_;
    std::string movie_;
    std::vector<uint32_t> offsets_;
    std::vector<uint8_t> packed_, raw_, picture_;
    uint32_t at_ = 0, place_ = 0;  // the next picture, and where the file stands
};

// Host: one picture after the other, each header().bytes() of BC1 blocks in rows.
class ScreenFilmWriter {
public:
    ScreenFilmWriter(int width, int height, float rate, uint32_t flags, std::string movie);
    // False when the size is wrong. `kept`: a block stays when its pixels move by less than this, mean square.
    bool add(const std::vector<uint8_t>& rows, float kept = 4.f);
    std::vector<uint8_t> finish() const;

private:
    ScreenFilmHeader header_;
    std::string movie_;
    std::vector<uint8_t> shown_, body_;
    std::vector<uint32_t> ends_;
};

// What the scripts did to a film: the value of its "film" in MeMaterialParams.
constexpr float kFilmStopped = 0, kFilmPaused = 1, kFilmPlays = 2;

// Which picture is due. A film that is out of sight stands still, so nothing is read for it.
class ScreenFilmClock {
public:
    // Pictures to read now, 0 to `most`. A long frame loses time and not pictures.
    int step(float dt, float rate, bool runs, int most = 4) {
        if (!runs || !(rate > 0) || !(dt > 0)) return 0;
        owed_ += dt * rate;
        const int n = int(owed_);
        if (n <= 0) return 0;
        owed_ -= float(n);
        return n < most ? n : most;
    }

private:
    float owed_ = 0;
};

}  // namespace amr
