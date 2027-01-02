// Usage: me_image_check --scenes <chapter dir> --captures <dir> --cameras <tsv>
//                       [--exceptions <tsv>] [--freeze <tsv>] [--report <tsv>]
//                       [--data <game data> --plain <dir with <zone>/plain> [--chapter SP01b]]
//
// Compares cooked scenes with captures of the PC game (tools/image_check).
// With --data the picture gets the haze toward the sun and the colour curve of the PC at each camera.
// Exits with 1 when a surface is further from the PC than the tolerance, or
// than its recorded exception.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

#include "me_image_check.h"

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::me;
using namespace amr::me::image_check;

namespace {
constexpr float kTolerance = .15f;  // of the display range
constexpr float kDrift = .03f;      // allowed on top of a recorded exception
constexpr int kMinPixels = 60;      // of 320x180

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

std::vector<std::vector<std::string>> table(const fs::path& path, size_t columns) {
    std::ifstream in(path);
    if (!in) fail("cannot open " + path.string());
    std::vector<std::vector<std::string>> rows;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> row;
        std::stringstream cells(line);
        for (std::string cell; std::getline(cells, cell, '\t');) row.push_back(cell);
        if (row.size() < columns) fail(path.string() + ": short row: " + line);
        rows.push_back(row);
    }
    return rows;
}

// 32-bit top-down BMP of the recorder, averaged down to the size of the check.
std::vector<float> capture(const fs::path& path, int w, int h) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(in), {}};
    int32_t size[2]{};
    uint32_t start = 0;
    uint16_t bits = 0;
    if (b.size() > 54) {
        std::memcpy(&start, &b[10], 4);
        std::memcpy(size, &b[18], 8);
        std::memcpy(&bits, &b[28], 2);
    }
    const int iw = size[0], ih = -size[1];
    if (bits != 32 || iw < w || ih < h || iw % w || ih % h || iw / w != ih / h ||
        b.size() < start + size_t(iw) * ih * 4) fail(path.string() + ": not a capture of the recorder");
    const int step = iw / w;
    std::vector<float> out(size_t(w) * h * 3);
    for (int y = 0; y < h * step; ++y) for (int x = 0; x < w * step; ++x) for (int k = 0; k < 3; ++k)
        out[(size_t(y / step) * w + x / step) * 3 + k] +=
            uint8_t(b[start + (size_t(y) * iw + x) * 4 + 2 - k]) / (255.f * step * step);
    return out;
}

int run(int argc, char** argv) {
    std::map<std::string, std::string> arg;
    for (int i = 1; i + 1 < argc; i += 2) arg[argv[i]] = argv[i + 1];
    if (argc % 2 == 0 || !arg.count("--scenes") || !arg.count("--captures") || !arg.count("--cameras"))
        fail("usage: me_image_check --scenes <chapter dir> --captures <dir> --cameras <tsv> "
             "[--exceptions <tsv>] [--freeze <tsv>] [--report <tsv>] [--data <game data> --plain <dir> [--chapter SP01b]]");
    if (!arg.count("--data") && (arg.count("--plain") || arg.count("--chapter"))) fail("--plain and --chapter need --data");
    std::vector<Camera> cameras;
    for (const auto& r : table(arg["--cameras"], 10)) {
        Camera c;
        c.zone = r[0];
        c.name = r[1];
        float* to[] = {&c.eye[0], &c.eye[1], &c.eye[2], &c.yaw, &c.pitch, &c.fov, &c.exposure, &c.gamma};
        for (int i = 0; i < 8; ++i) *to[i] = std::stof(r[2 + i]);
        cameras.push_back(c);
    }
    if (cameras.empty()) fail("no camera");
    struct Exception { float error; std::string reason; bool used = false; };
    std::map<std::pair<std::string, std::string>, Exception> known;
    if (arg.count("--exceptions"))
        for (const auto& r : table(arg["--exceptions"], 4)) known[{r[0], r[1]}] = {std::stof(r[2]), r[3]};

    std::ofstream report, freeze;
    if (arg.count("--report")) report.open(arg["--report"]);
    if (arg.count("--freeze")) freeze.open(arg["--freeze"]);
    report << "camera\tmaterial\tpixels\terror\tpc\tours\tstate\tstack\n";
    freeze << "# camera\tmaterial\terror\treason\n";

    const fs::path root = arg["--scenes"];
    int red = 0, checked = 0, excused = 0;
    std::map<std::string, std::set<std::string>> all, seen;
    std::string zone;
    vita::SceneData scene;
    std::vector<Texels> images;
    std::vector<char> loaded;
    std::vector<Grade> curves;  // of the cameras of this zone that follow each other
    size_t curves_from = 0;
    for (size_t at = 0; at < cameras.size(); ++at) {
        const auto& cam = cameras[at];
        const auto dir = root / cam.zone / "scene";
        if (cam.zone != zone) {
            std::string why;
            fs::path file;
            for (const auto& e : fs::directory_iterator(dir)) if (e.path().extension() == ".vsc") file = e.path();
            if (!load_scene_file(file.string(), &scene, &why)) fail(file.string() + ": " + why);
            zone = cam.zone;
            if (arg.count("--data")) {
                size_t end = at;
                while (end < cameras.size() && cameras[end].zone == zone) ++end;
                curves = grades(arg["--data"], arg.count("--plain") ? arg["--plain"] : root.string(),
                                arg.count("--chapter") ? arg["--chapter"] : "SP01b", cameras, at, end);
                curves_from = at;
            }
            images.assign(scene.textures.size(), {});
            loaded.assign(scene.textures.size(), 0);
            for (const auto& d : scene.draws)
                if (d.material_index >= 0) all[zone].insert(scene.materials[d.material_index].name);
        }
        auto texture = [&](int i) -> const Texels& {
            if (!loaded[i]) {
                TextureData tex;
                std::string why;
                const auto shared = root / "textures" / scene.textures[i], own = dir / scene.textures[i];
                if (!read_vita_texture((fs::exists(own) ? own : shared).string(), &tex, &why) ||
                    !decode_texels(tex, &images[i], &why)) fail(scene.textures[i] + ": " + why);
                loaded[i] = 1;
            }
            return images[i];
        };
        auto frame = shade(scene, texture, cam, 320, 180);
        if (!curves.empty()) add_haze(curves[at - curves_from].haze, cam, frame);
        for (int i = 0; i < frame.w * frame.h; ++i) for (const auto& l : frame.layers[i])
            seen[zone].insert(scene.materials[scene.draws[l.draw].material_index].name);
        const auto pc = capture(fs::path(arg["--captures"]) / (cam.name + ".bmp"), frame.w, frame.h);
        for (const auto& s : compare(scene, frame, cam, pc, kMinPixels, curves.empty() ? nullptr : &curves[at - curves_from])) {
            ++checked;
            const auto it = known.find({cam.name, s.material});
            const bool wrong = s.error > kTolerance;
            if (wrong && it != known.end()) it->second.used = true;
            const bool covered = it != known.end() && s.error <= it->second.error + kDrift;
            const char* state = !wrong ? "ok" : covered ? "exception" : "RED";
            red += wrong && !covered;
            excused += wrong && covered;
            char line[256];
            std::snprintf(line, sizeof line, "%d\t%.3f\t%.2f %.2f %.2f\t%.2f %.2f %.2f\t%s", s.pixels, s.error,
                          s.pc[0], s.pc[1], s.pc[2], s.ours[0], s.ours[1], s.ours[2], state);
            report << cam.name << '\t' << s.material << '\t' << line << '\t' << s.through << '\n';
            if (wrong && !covered) {
                std::cout << "RED " << cam.name << ' ' << s.material << ": " << line << '\n';
                if (!s.through.empty()) std::cout << "    seen through: " << s.through << '\n';
            }
            if (wrong) freeze << cam.name << '\t' << s.material << '\t' << s.error << "\t"
                              << (it != known.end() ? it->second.reason : "not examined") << '\n';
        }
    }
    for (const auto& [key, e] : known)
        if (!e.used) std::cout << "exception no longer needed: " << key.first << ' ' << key.second << '\n';
    for (const auto& [z, names] : all) {
        report << "# " << z << " materials no camera has seen:";
        size_t unseen = 0;
        for (const auto& n : names) if (!seen[z].count(n)) { ++unseen; report << ' ' << n; }
        report << '\n';
        std::cout << z << ": " << names.size() - unseen << " of " << names.size() << " materials seen\n";
    }
    std::cout << checked << " surfaces, " << red << " red, " << excused << " exceptions, "
              << (curves.empty() ? "WITHOUT the haze and the colour curve of the PC" : "with the haze and the colour curve of the PC") << '\n';
    return red ? 1 : 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "me_image_check: " << e.what() << '\n';
        return 2;
    }
}
