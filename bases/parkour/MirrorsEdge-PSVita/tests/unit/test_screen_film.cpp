#include "test.h"

#include <cstring>
#include <filesystem>
#include <fstream>

#include "core/gxm_swizzle.h"
#include "core/me_material_params.h"
#include "core/screen_film.h"
#include "core/screen_ink.h"
#include "core/texture.h"
#include "core/ui/picture_pack.h"
#include "core/ui/widget_text.h"
#include "vita/me_scene_material.h"

using namespace amr;

namespace {
std::vector<uint8_t> rows(int width, int height, int turn) {
    std::vector<uint8_t> out(size_t(width) * height / 2);
    for (size_t i = 0; i < out.size() / 8; ++i) {
        const uint16_t a = uint16_t(0x8410 + (int(i) % 7 == turn ? 0x6000 : 0)), b = uint16_t(i & 31);
        const uint32_t bits = uint32_t(i) * 2654435761u;
        std::memcpy(&out[i * 8], &a, 2);
        std::memcpy(&out[i * 8 + 2], &b, 2);
        std::memcpy(&out[i * 8 + 4], &bits, 4);
    }
    return out;
}
std::string temporary(const std::vector<uint8_t>& bytes) {
    const auto path = (std::filesystem::temp_directory_path() / "amr_test_screen.film").string();
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    return path;
}
}  // namespace

TEST(screen_film_gives_each_picture_back_and_turns) {
    ScreenFilmWriter writer(64, 32, 15.f, kScreenFilmLoops, "A.B.Film");
    for (int i = 0; i < 5; ++i) CHECK(writer.add(rows(64, 32, i), 0.f));
    CHECK(!writer.add(rows(32, 32, 0)));
    ScreenFilm film;
    std::string why;
    CHECK(film.open(temporary(writer.finish()), why));
    CHECK_EQ(film.header().pictures, 5u);
    CHECK(film.movie() == "A.B.Film");
    for (int i = 0; i < 12; ++i) {
        CHECK(film.next(why));
        std::vector<uint8_t> want;
        CHECK(gxm_swizzle_mip(rows(64, 32, i % 5).data(), 1024, 16, 8, 8, &want, &why));
        CHECK(film.picture() == want);
        CHECK_EQ(film.last(), i % 5 == 4);
    }
}

TEST(screen_film_refuses_a_damaged_file) {
    ScreenFilmWriter writer(64, 32, 15.f, 0, "A.B.Film");
    for (int i = 0; i < 3; ++i) CHECK(writer.add(rows(64, 32, i), 0.f));
    const auto good = writer.finish();
    // Whatever byte is wrong, and wherever the file stops: an error, or pictures of the right size.
    for (size_t at = 0; at < good.size(); at += 7) for (const bool cut : {false, true}) {
        auto bad = good;
        if (cut) bad.resize(at); else bad[at] ^= 0x5a;
        ScreenFilm film;
        std::string why;
        if (!film.open(temporary(bad), why)) { CHECK(!why.empty()); continue; }
        for (int i = 0; i < 4 && film.next(why); ++i) CHECK_EQ(film.picture().size(), film.header().bytes());
    }
}

// A film of a load: the size of the screen, blocks in rows, drawn by the processor. What stays on the screen from the pictures
// before is right, also once the film has turned.
TEST(screen_film_in_rows_draws_over_the_screen) {
    constexpr int width = 60, height = 20, stride = 64;
    ScreenFilmWriter writer(width, height, 30.f, kScreenFilmLoops | kScreenFilmRows, "loadingfaith01");
    for (int i = 0; i < 4; ++i) CHECK(writer.add(rows(width, height, i), 0.f));
    ScreenFilm film;
    std::string why;
    CHECK(film.open(temporary(writer.finish()), why));
    CHECK(film.picture().empty());
    std::vector<uint32_t> screen(stride * height, 7u);
    for (int turn = 0; turn < 9; ++turn) {
        CHECK(film.next(why));
        film.draw(screen.data(), stride);
        const auto want = rows(width, height, turn % 4);
        size_t wrong = 0;
        for (int y = 0; y < height; ++y) for (int x = 0; x < stride; ++x) {
            const uint32_t is = screen[size_t(y) * stride + size_t(x)];
            if (x >= width) { wrong += is != 7u; continue; }
            const uint8_t* block = &want[size_t(y / 4 * (width / 4) + x / 4) * 8];
            uint16_t c[2];
            uint32_t bits;
            std::memcpy(c, block, 4);
            std::memcpy(&bits, block + 4, 4);
            const unsigned pick = bits >> (2 * (y % 4 * 4 + x % 4)) & 3;
            const auto red = [&](uint16_t v) { return unsigned(v >> 11) * 33 / 4; };
            const unsigned a = red(c[0]), b = red(c[1]);  // c[0] > c[1] in all of these blocks
            const unsigned r = pick == 0 ? a : pick == 1 ? b : pick == 2 ? (2 * a + b) / 3 : (a + 2 * b) / 3;
            wrong += (is & 255) != r || is >> 24 != 255;
        }
        CHECK_EQ(wrong, size_t(0));
    }
}

TEST(screen_film_keeps_the_blocks_that_do_not_change) {
    ScreenFilmWriter still(64, 32, 15.f, 0, "A"), moving(64, 32, 15.f, 0, "A");
    for (int i = 0; i < 9; ++i) CHECK(still.add(rows(64, 32, 0)) && moving.add(rows(64, 32, i % 7)));
    CHECK(still.finish().size() < 1400);  // one picture, then nearly nothing
    CHECK(moving.finish().size() > 2 * still.finish().size());
}

TEST(screen_film_clock_follows_the_rate_and_drops_the_time_of_a_long_frame) {
    ScreenFilmClock clock;
    int read = 0;
    for (int i = 0; i < 300; ++i) read += clock.step(.03125f, 16.f, true);
    CHECK_EQ(read, 150);
    CHECK_EQ(clock.step(3.f, 16.f, true), 4);
    CHECK_EQ(clock.step(.03125f, 16.f, false), 0);
    CHECK_EQ(clock.step(.0625f, 16.f, true), 1);
}

TEST(screen_material_names_the_film_and_the_time) {
    using vita::MeMaterialLook;
    MeMaterialLook look, back;
    look.film = "0123456789abcdef";
    std::string path;
    size_t slot = 0;
    CHECK(back.parse(look.name("M_LCDScreens.A.B", 7), &path, &slot));
    CHECK(back.film == look.film);
    CHECK(path == "M_LCDScreens.A.B");
    CHECK_EQ(slot, size_t(7));

    vita::SceneData scene;
    scene.materials.resize(5);
    scene.materials[0].name = "Screen";
    for (int i = 1; i < 4; ++i) {
        MeMaterialLook timed;
        timed.from = float(i * 5);
        timed.turn = 20;
        scene.materials[size_t(i)].name = timed.name("Screen", 0);
    }
    scene.materials[4].name = look.name("Screen", 0);
    vita::MeMaterialStates states(scene);
    MeMaterialParams params;
    size_t shown = 0;
    const size_t want[] = {0, 0, 1, 1, 2, 2, 3, 3, 0, 0, 1};
    for (int i = 0; i < 11; ++i) {
        states.capture(params, i * 2.5, [&](size_t material, size_t to) { CHECK_EQ(material, size_t(0)); shown = to; });
        CHECK_EQ(shown, want[i]);
    }
}

namespace {
// A page of 32x32 texels, white with an opacity that no two neighbours share.
ui::PicturePack& page_of_letters() {
    static ui::PicturePack pack;
    if (pack.is_open()) return pack;
    TextureData texture;
    texture.path = "Fonts.Page";
    texture.format = TextureFormat::A8R8G8B8;
    TextureMip mip;
    mip.width = mip.height = 32;
    for (int i = 0; i < 32 * 32; ++i) mip.data.insert(mip.data.end(), {255, 255, 255, uint8_t(i * 37)});
    texture.mips.push_back(mip);
    std::string why;
    const auto path = (std::filesystem::temp_directory_path() / "amr_test_letters.meup").string();
    std::vector<ui::PictureSource> sources(1);
    CHECK(ui::make_picture(texture, false, 0, &sources[0], &why));
    CHECK(ui::write_picture_pack(path, sources, &why));
    CHECK(pack.open(path, &why));
    return pack;
}
LoadingWords two_letters() {
    LoadingWords words;
    words.pages = {"Fonts.Page"};
    LoadingWords::Letter a;  // texel for pixel
    a.x = 3, a.y = 5, a.w = 20, a.h = 9, a.u0 = 4 / 32.f, a.v0 = 6 / 32.f, a.u1 = 24 / 32.f, a.v1 = 15 / 32.f;
    a.color[0] = 1, a.color[3] = 1;  // red
    auto b = a;                      // over the first one, black, half as strong
    b.x = 10, b.color[0] = 0, b.color[3] = .5f;
    words.letters = {a, b};
    return words;
}
}  // namespace

TEST(screen_ink_mixes_the_letters_over_the_picture) {
    ScreenInk ink;
    std::string why;
    CHECK(ink.make(two_letters(), page_of_letters(), 64, 32, &why));
    std::vector<uint32_t> screen(70 * 32, 0xff804020u);
    ink.draw(screen.data(), 70);
    int far = 0, touched = 0;
    for (int y = 0; y < 32; ++y) for (int x = 0; x < 70; ++x) {
        float want[3] = {0x20, 0x40, 0x80};
        const auto lay = [&](int left, float red, float strength) {
            if (x < left || x >= left + 20 || y < 5 || y >= 14) return;
            const float a = uint8_t(((y - 5 + 6) * 32 + x - left + 4) * 37) / 255.f * strength;
            want[0] = want[0] * (1 - a) + red * a, want[1] *= 1 - a, want[2] *= 1 - a;
            ++touched;
        };
        lay(3, 255, 1), lay(10, 0, .5f);
        for (int k = 0; k < 3; ++k) far += std::abs(float(screen[size_t(y * 70 + x)] >> (8 * k) & 255) - want[k]) > 1.6f;
    }
    CHECK_EQ(touched, 2 * 20 * 9);
    CHECK_EQ(far, 0);
    LoadingWords missing = two_letters();
    missing.pages = {"Fonts.Other"};
    CHECK(!ink.make(missing, page_of_letters(), 64, 32, &why) && !ink);
    CHECK(why.find("Fonts.Other") != std::string::npos);
}

// Red without the words in ScreenFilm::draw: each picture of the film wipes them.
TEST(screen_film_keeps_the_words_over_each_picture) {
    ScreenFilmWriter writer(64, 32, 30.f, kScreenFilmLoops | kScreenFilmRows, "LoadingFaith01");
    for (int i = 0; i < 5; ++i) CHECK(writer.add(rows(64, 32, i), 0.f));
    ScreenFilm film, plain;
    ScreenInk ink;
    std::string why;
    const auto path = temporary(writer.finish());
    CHECK(film.open(path, why) && plain.open(path, why));
    CHECK(ink.make(two_letters(), page_of_letters(), 64, 32, &why));
    std::vector<uint32_t> screen(64 * 32, 0xffffffffu), below = screen;
    ink.draw(screen.data(), 64);
    for (int i = 0; i < 12; ++i) {
        CHECK(film.next(why) && plain.next(why));
        film.draw(screen.data(), 64, &ink);
        plain.draw(below.data(), 64);
        auto want = below;
        ink.draw(want.data(), 64);
        CHECK(want != below && screen == want);
    }
}

TEST(ui_paragraph_breaks_at_spaces_and_inside_a_long_word) {
    ui::Font font;
    font.characters.resize(128);
    for (auto& c : font.characters) c.w = 10, c.h = 20;
    font.textures = {1};
    font.prepare();
    const auto lines = [&](std::u16string_view text) {
        std::vector<ui::ParagraphLine> found;
        ui::paragraph(font, 540.f, 100.f, 55.f, text, found);
        std::string out;
        for (const auto& line : found) {
            for (const char16_t c : text.substr(line.first, line.count)) out += char(c);
            out += "@" + std::to_string(int(line.y)) + "|";
        }
        return out;
    };
    CHECK(lines(u"one two six") == "one@100|two@120|six@140|");
    CHECK(lines(u"a  bc") == "a  bc@100|");
    CHECK(lines(u"abcdefgh ij") == "abcde@100|fgh@120|ij@140|");
    CHECK(lines(u"ab\ncd") == "ab@100|cd@120|");
    CHECK(lines(u"ab\n\ncd") == "ab@100|cd@140|");
    CHECK(lines(u"\nab").empty() && lines(u"").empty());
}
