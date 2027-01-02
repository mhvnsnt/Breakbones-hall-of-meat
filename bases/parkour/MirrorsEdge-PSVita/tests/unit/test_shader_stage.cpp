// The console refuses a program that is loaded for the other stage, and then no level starts. No host play loads one,
// so the host reads the calls and the first bytes of the compiled programs.
#include "test.h"
#include "vita/surface_effect.h"
#include "vita/texture_layout.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>

namespace {
std::string whole(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
// "tex_v" is a vertex program. "tex_f", "tex_lit_f_lean" are pixel programs. 0: the name says nothing.
char stage(const std::string& name) {
    std::smatch m;
    return std::regex_search(name, m, std::regex("_([vf])(_|$)")) ? m[1].str()[0] : 0;
}
}

TEST(shader_calls_name_the_stage_of_the_program) {
    const std::filesystem::path root = AMR_SOURCE_DIR;
    const std::regex call("load_program\\(([^;]*?),\\s*\"app0:shaders\"\\s*,\\s*([^,]+?)\\s*,"), text("\"([a-z0-9_]+)\"");
    int named = 0, tables = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root / "src/vita")) {
        if (entry.path().extension() != ".cpp") continue;
        const std::string source = whole(entry.path());
        for (std::sregex_iterator it(source.begin(), source.end(), call), end; it != end; ++it) {
            const std::string names = (*it)[1], vertex = (*it)[2];
            int here = 0;
            for (std::sregex_iterator n(names.begin(), names.end(), text); n != end; ++n) {
                const std::string name = (*n)[1];
                const char want = stage(name);
                if (!want) continue;  // a word that is compared, as in grade_mode_ == "off"
                ++here;
                const bool right = vertex == (want == 'v' ? "true" : "false");
                if (!right) std::printf("    %s loads %s with vertex = %s\n", entry.path().filename().string().c_str(), name.c_str(), vertex.c_str());
                CHECK(right);
                CHECK(std::filesystem::exists(root / "shaders" / (name + ".gxp")));
            }
            ++(here ? named : tables);
        }
    }
    std::printf("    %d calls with a name, %d that take it from a table\n", named, tables);
    CHECK(named > 30);
}

// The player of the console gives two planes, NV12. Read as three, a blue film was grey with stripes. No host plays one.
TEST(shader_reads_the_picture_of_a_film_as_two_planes) {
    const std::string source = whole(std::filesystem::path(AMR_SOURCE_DIR) / "src/vita/me_film_gxm.cpp");
    const std::string call = "sceGxmTextureInitLinear(&picture_, info.pData, ", format = "SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC0,";
    const auto at = source.find(call);
    CHECK(at != std::string::npos && source.compare(at + call.size(), format.size(), format) == 0);
}

TEST(shader_programs_are_of_the_stage_in_their_name) {
    int seen = 0;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(AMR_SOURCE_DIR) / "shaders")) {
        if (entry.path().extension() != ".gxp") continue;
        const std::string name = entry.path().stem().string(), bytes = whole(entry.path());
        CHECK(bytes.size() > 24 && bytes.compare(0, 4, std::string("GXP\0", 4)) == 0);
        if (bytes.size() <= 24) continue;
        const char is = bytes[20] & 1 ? 'f' : 'v';  // the lowest bit of the program's flags
        if (stage(name) != is) std::printf("    %s is a program of stage %c\n", name.c_str(), is);
        CHECK_EQ(stage(name), is);
        ++seen;
    }
    CHECK(seen > 100);
}

// The card has no moving_surfaces.flag and no distortion.flag. A level with water was refused without them.
TEST(shader_water_asks_for_no_switch_of_the_card) {
    const std::string source = whole(std::filesystem::path(AMR_SOURCE_DIR) / "src/vita/render.cpp");
    const auto from = source.find("bool Renderer::make_material_shaders("), to = source.find("\n}", from);
    CHECK(from != std::string::npos && to != std::string::npos);
    const std::string body = source.substr(from, to - from);
    CHECK(body.find("->water") != std::string::npos);
    for (const char* word : {"!moving_surfaces", "!distortion", "!scene_target_"}) CHECK(body.find(word) == std::string::npos);
    CHECK(source.find("SurfaceEffect::pass(distortion || (water_.vs && water_bends),") != std::string::npos);
}

namespace {
// Binary16 spacing for nonnegative codes. Model the rounding at each half
// operation independently of the compiler used to run this test.
float half_code(float x) {
    if (x == 0) return 0;
    const int shift = std::max(-24, std::ilogb(x) - 10);
    return std::ldexp(std::nearbyint(std::ldexp(x, -shift)), shift);
}
float linear_water(float x) {
    return std::max({x*255/1023, (510*x-64)/1023, (387*255*x/96-259)/1023,
                     (508*255*(x-1)/63+1023)/1023});
}
int water_code(float frame, float source, float alpha, bool vertex) {
    const float d = std::max({frame, 2*frame-64, 4*frame-256, 8*frame-1024});
    if (!vertex) {
        const float x = d/1023 + alpha*(source-d/1023);
        return int(std::min({255.f, 1023*x, 511.5f*x+32, 255.75f*x+64, 127.875f*x+128})+.5f);
    }
    const float x = half_code(d + alpha*(source*1023-d));
    const float code = std::min({255.f, x, half_code(.5f*x+32), half_code(.25f*x+64), half_code(.125f*x+128)});
    return int(half_code(code+.5f));
}
}

TEST(shader_water_vertex_pan_and_frame_codes) {
    using amr::vita::WaterSheet;
    WaterSheet sheet;
    for (int i=0; i<6; ++i) sheet.pan[i] = {1.f+i*.125f, 2.f-i*.125f, -.031f*(1+i), .023f*(6-i)};
    int worst[3]{};
    // Perspective-correct weights, two independent UV sets, repeating
    // bilinear ramps. Mutants exchange UV sets for B or omit the scroll.
    for (int t=0; t<13; ++t) for (int u=0; u<=64; ++u) for (int v=0; v<=64-u; ++v) {
        const float sum = 64-u-v + u*.5f + v*.25f;
        const float w = u*.5f/sum, h = v*.25f/sum;
        float sample[4][6]{};
        for (int layer=0; layer<6; ++layer) {
            const auto pan = sheet.at(layer, t*3.71f);
            for (int path=0; path<4; ++path) {
                float value = 0;
                for (int k=0; k<2; ++k) {
                    const float a = layer==4 && path!=2 ? -.75f : .125f;
                    const float b = k ? -1.5f : 2.f, c = k ? 3.f : -.375f;
                    auto transform = [&](float x) { return x*pan[k]+(path==3 ? 0 : pan[k+2]); };
                    const float x = path ? (1-w-h)*transform(a)+w*transform(b)+h*transform(c)
                                         : transform((1-w-h)*a+w*b+h*c);
                    value += .5f*std::abs(2*(x-std::floor(x))-1);
                }
                sample[path][layer] = linear_water(.5f+.5f*value);
            }
        }
        for (int channel=0; channel<3; ++channel) for (float tint : {0.f,.02f,.25f,1.f}) {
            int ref = 0;
            for (int path=0; path<4; ++path) {
                const auto* s = sample[path];
                const float alpha = WaterSheet::coverage(w,s[5],s[4],s[3],s[2],.9f);
                const int code = water_code(float((u*11+v*7+channel*83+t)%256),
                    (2*s[0]*s[1]+tint)*(channel+1)*.5f, std::max(0.f,alpha), path!=0);
                if (!path) ref = code;
                else worst[path-1] = std::max(worst[path-1],std::abs(code-ref));
            }
        }
    }
    std::printf("    water max RGB %d/255, mutant maxima %d %d\n",worst[0],worst[1],worst[2]);
    CHECK(worst[0] <= 1);
    CHECK(worst[1] > 1);
    CHECK(worst[2] > 1);
}

TEST(bc1_cube_mip_offsets) {
    using namespace amr::vita;
    constexpr size_t offsets[] = {0, 8192, 10240, 10752, 10880, 10912, 10920, 10928};
    size_t cursor = 0;
    for (unsigned i = 0; i < 8; ++i) {
        CHECK_EQ(cursor, offsets[i]);
        const unsigned blocks = ((128u >> i) + 3) / 4;
        cursor += texture_mip_stride(8 * blocks * blocks, true);
    }
    CHECK_EQ(cursor, 10936u);
    const size_t used = texture_chain_bytes(cursor);
    CHECK_EQ(used, 10944u);
    CHECK_EQ(cube_face_stride(used, 128, 8), 12288u);
    CHECK_EQ(texture_mip_stride(8, false), 16u);
    CHECK_EQ(texture_mip_stride(17, false), 32u);
}

TEST(shader_water_bend_is_opt_in) {
    CHECK(!amr::vita::water_bends);
    struct Flags {
        bool on, off;
        bool has(const std::string& flag) const {
            return (on && flag == "water_bend.flag") || (off && flag == "water_bend_off.flag");
        }
    };
    for (bool on : {false,true})
        for (bool off : {false,true})
            CHECK_EQ(amr::vita::water_bend_enabled(Flags{on,off}), on && !off);
}
