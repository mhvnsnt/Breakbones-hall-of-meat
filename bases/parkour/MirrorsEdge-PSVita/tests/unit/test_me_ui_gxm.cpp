#include <algorithm>
#include <cstring>
#include <map>
#include <random>

#include "core/instance.h"
#include "core/linker.h"
#include "core/texture.h"
#include "temp_dir.h"
#include "test.h"
#include "vita/me_ui_gxm.h"

using namespace amr;
using namespace amr::ui;
using amr::vita::MeUiGxm;

namespace {

TextureData texture(const std::string& path, TextureFormat format, int side, uint8_t fill) {
    TextureData t;
    t.path = path, t.format = format;
    TextureMip mip;
    mip.width = mip.height = side;
    const uint32_t bytes = picture_level_bytes(uint8_t(format), uint32_t(side), uint32_t(side));
    for (uint32_t i = 0; i < bytes; ++i) mip.data.push_back(uint8_t(fill + i));
    t.mips.push_back(mip);
    return t;
}

// Textures that are only names: the pack is asked by path.
struct Names {
    std::vector<std::unique_ptr<Object>> objects;
    Object* add(const std::string& name) {
        objects.push_back(std::make_unique<Object>());
        objects.back()->name = names().make(name.c_str());
        return objects.back().get();
    }
};

struct Fixture {
    amrtest::TempDir dir{"me-ui-XXXXXX"};
    const std::string file = dir.path + "/menus.meup";
    Names made;
    std::vector<Object*> textures;
    std::vector<std::vector<uint8_t>> rows;
    explicit Fixture(int count, TextureFormat format = TextureFormat::DXT5, int side = 256) {
        std::vector<PictureSource> all;
        std::string error;
        for (int i = 0; i < count; ++i) {
            textures.push_back(made.add("Picture_" + std::to_string(i)));
            const auto t = texture(textures.back()->path(), format, side, uint8_t(i * 17));
            rows.emplace_back();
            CHECK(decode_texture_mip(t.mips.front(), t.format, &rows.back(), &error));
            all.emplace_back();
            CHECK(make_picture(t, false, 3, &all.back(), &error));
        }
        CHECK(write_picture_pack(file, std::move(all), &error));
    }
};

Quad quad(Object* texture, float x, float y, float w, float h) {
    Quad q;
    q.texture = texture;
    const float xs[] = {x, x + w, x + w, x}, ys[] = {y, y, y + h, y + h};
    std::copy(xs, xs + 4, q.x), std::copy(ys, ys + 4, q.y);
    q.u0 = q.v0 = 0, q.u1 = q.v1 = 1;
    q.color[0] = q.color[1] = q.color[2] = q.color[3] = 1;
    return q;
}

bool shows(const MeUiGxm& gxm, const Fixture& f, size_t draw, int texture) {
    const int at = gxm.draws()[draw].picture;
    if (at < 0) return false;
    const auto& p = gxm.loaded()[size_t(at)];
    std::vector<uint8_t> rgba;
    return p.texture == f.textures[size_t(texture)] && p.slab >= 0 &&
        picture_rows(gxm.pack()[size_t(p.source)], gxm.texels(p), &rgba, nullptr) && rgba == f.rows[size_t(texture)];
}

}  // namespace

TEST(picture_pack_gives_back_the_texels_of_each_format) {
    for (const auto format : {TextureFormat::DXT1, TextureFormat::DXT3, TextureFormat::DXT5, TextureFormat::B8G8R8A8, TextureFormat::G8}) {
        Fixture f(3, format, 64);
        PicturePack pack;
        std::string error;
        CHECK(pack.open(f.file, &error) && pack.size() == 3 && pack.find("Picture_9") < 0);
        for (int i = 0; i < 3; ++i) {
            const int at = pack.find(f.textures[size_t(i)]->path());
            CHECK(at >= 0);
            std::vector<uint8_t> data(pack[size_t(at)].bytes), rgba;
            CHECK(pack.read(size_t(at), data.data()) && picture_rows(pack[size_t(at)], data.data(), &rgba, &error));
            CHECK(rgba == f.rows[size_t(i)]);
        }
    }
}

TEST(picture_pack_refuses_a_file_that_is_cut_or_changed) {
    Fixture f(2, TextureFormat::DXT1, 64);
    std::vector<char> good;
    if (std::FILE* in = std::fopen(f.file.c_str(), "rb")) {
        for (int c; (c = std::fgetc(in)) != EOF;) good.push_back(char(c));
        std::fclose(in);
    }
    const auto opens = [&](const std::vector<char>& data) {
        std::FILE* out = std::fopen(f.file.c_str(), "wb");
        std::fwrite(data.data(), 1, data.size(), out);
        std::fclose(out);
        PicturePack pack;
        return pack.open(f.file, nullptr);
    };
    CHECK(opens(good));
    for (size_t n : {size_t(0), size_t(10), size_t(30), good.size() - 1}) CHECK(!opens({good.begin(), good.begin() + std::ptrdiff_t(n)}));
    for (size_t at : {0, 4, 6, 24 + 4, 24 + 8, 24 + 12, 24 + 16}) {  // the header, then a size, a format, a place and a length
        auto bad = good;
        bad[at] = char(bad[at] ^ 0x5a);
        CHECK(!opens(bad));
    }
}

TEST(me_ui_gxm_draws_the_list_from_the_pack) {
    Fixture f(3);
    MeUiGxm gxm;
    CHECK(gxm.init(f.file) && gxm.flush());
    DrawList list;
    list.quads = {quad(f.textures[0], 0, 0, 10, 10), quad(nullptr, 5, 5, 10, 10), quad(f.textures[2], 100, 0, 10, 10), quad(f.textures[0], 200, 0, 10, 10)};
    gxm.stage(list, {960, 544, 0, true, .5f});
    CHECK(gxm.draws().empty());  // nothing before the frame is retired
    CHECK(gxm.flush() && gxm.veil() && gxm.fade() == .5f && gxm.draws().size() == 3 && gxm.counts().draws == 4 && gxm.counts().left_out == 0);
    CHECK(shows(gxm, f, 0, 0) && gxm.draws()[0].quads == 2 && gxm.draws()[1].picture == -1 && shows(gxm, f, 2, 2));
    CHECK(gxm.vertices()[4].x == 200 && gxm.vertices()[2].x == 10 && gxm.vertices()[2].u == 1);
    CHECK(gxm.counts().reads == 2 && gxm.counts().video_bytes == MeUiGxm::kSlab && gxm.counts().main_bytes == 0);
    gxm.stage(list, {});
    CHECK(gxm.flush() && gxm.counts().reads == 2 && !gxm.veil());  // read once
    gxm.close();
    CHECK(!gxm.ready() && gxm.counts().video_bytes == 0 && gxm.counts().main_bytes == 0);
}

TEST(me_ui_gxm_cuts_what_is_too_long_and_leaves_out_what_has_no_picture) {
    Fixture f(1);
    MeUiGxm gxm;
    CHECK(gxm.init(f.file));
    DrawList list;
    for (int i = 0; i < 1300; ++i) list.quads.push_back(quad(f.textures[0], float(i % 90) * 10, float(i / 90) * 10, 9, 9));
    list.quads.push_back(quad(f.made.add("Nobody"), 0, 500, 9, 9));
    gxm.stage(list, {});
    CHECK(gxm.flush() && gxm.draws().size() == 3 && gxm.counts().quads == 1300 && gxm.counts().left_out == 1);
    CHECK(gxm.draws()[1].first == 512 && gxm.draws()[2].first == 1024 && gxm.draws()[2].quads == 276);
    for (int i = 0; i < 400; ++i) list.quads.push_back(quad(f.textures[0], float(i % 90) * 10, 300 + float(i / 90) * 10, 9, 9));
    gxm.stage(list, {});
    CHECK(gxm.flush() && gxm.counts().quads == MeUiGxm::kQuads && gxm.counts().left_out == 1 + 1700 - MeUiGxm::kQuads);
}

// Pages one after the other in a small memory: each shows its own pictures, and what no page needs is given back.
TEST(me_ui_gxm_keeps_to_its_memory_from_page_to_page) {
    Fixture f(24);  // 64 KB each, four in a piece
    MeUiGxm gxm;
    CHECK(gxm.init(f.file));
    gxm.set_video_limit(2 * MeUiGxm::kSlab);
    std::mt19937 random(5);
    size_t main_pages = 0, reads = 0;
    for (int page = 0; page < 300; ++page) {
        DrawList list;
        std::vector<int> wanted;
        const int count = 1 + int(random() % (page < 200 ? 8 : 12));  // eight fit
        for (int i = 0; i < count; ++i) {
            wanted.push_back(int(random() % 24));
            list.quads.push_back(quad(f.textures[size_t(wanted.back())], float(i) * 20, 0, 40, 10));  // each on the one before
        }
        gxm.stage(list, {});
        CHECK(gxm.flush() && gxm.counts().left_out == 0);
        size_t quads = 0;
        for (size_t d = 0; d < gxm.draws().size(); ++d) {
            CHECK(shows(gxm, f, d, wanted[quads]));
            quads += gxm.draws()[d].quads;
        }
        CHECK(quads == size_t(count));
        CHECK(gxm.counts().video_bytes <= 2 * MeUiGxm::kSlab && gxm.counts().main_bytes <= (page < 200 ? 0 : MeUiGxm::kSlab));
        gxm.stage(list, {});  // a page that stays reads nothing, even when it does not fit in video memory
        reads = gxm.counts().reads;
        CHECK(gxm.flush() && gxm.counts().reads == reads);
        main_pages += gxm.counts().main_bytes != 0;
    }
    CHECK(main_pages > 0);
}
