#include "core/vfs.h"
#include "particle_look.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

namespace amr::particles {
namespace {
std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
}

struct Looks::Table { std::map<std::string,Look> rows; std::map<std::string,Shape> shapes; };

std::string look_line(const std::string& material, const Look& l) {
    char text[512];
    std::snprintf(text,sizeof text,"\t%s\t%d\t%d\t%d\t%d\t%d\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%.6g\t%d\t%.6g\t%.6g\t%.6g\t%.6g\t%d\t%d\t%d\t%.6g\t%.6g\t%.6g\t%.6g\t%d",l.texture.c_str(),
                  int(l.add),int(l.fade),int(l.alpha_from),int(l.tint_picture),int(l.tint_behind),double(l.picture[0]),double(l.picture[1]),
                  double(l.picture[2]),double(l.picture_behind),double(l.behind[0]),double(l.behind[1]),double(l.behind[2]),
                  double(l.strength),double(l.clip),double(l.opacity),double(l.opacity_behind),l.side,double(l.step),double(l.soft),
                  double(l.rim),double(l.rim_power),int(l.two_sided),int(l.jumps),l.ages ? 3 : l.steps ? 2 : int(l.pick),double(l.close),double(l.line),double(l.edge_least),double(l.edge_power),int(l.edge_white));
    return material+text;
}

bool read_look(const std::string& line, std::string* material, Look* out) {
    std::istringstream in(line);
    Look l;
    int add = 0, fade = 0, from = 0, tint = 0, tint_behind = 0, sides = 0, jumps = 0, pick = 0, white = 0;
    if (!std::getline(in,*material,'\t') || !std::getline(in,l.texture,'\t') || material->empty() || l.texture.empty()) return false;
    in >> add >> fade >> from >> tint >> tint_behind >> l.picture[0] >> l.picture[1] >> l.picture[2] >> l.picture_behind >>
        l.behind[0] >> l.behind[1] >> l.behind[2] >> l.strength >> l.clip >> l.opacity >> l.opacity_behind >> l.side >> l.step >> l.soft >>
        l.rim >> l.rim_power >> sides >> jumps >> pick >> l.close >> l.line >> l.edge_least >> l.edge_power >> white;
    if (!in || (pick == 1 && l.side != 2) || pick < 0 || pick > 3 || (pick >= 2 && l.side < 2) || l.side < 1 || l.side > 16 || fade < 0 || fade > int(Fade::Erode) || from < 0 || from > 3) return false;
    l.add = add != 0; l.fade = Fade(fade); l.alpha_from = uint8_t(from); l.tint_picture = tint != 0; l.tint_behind = tint_behind != 0; l.two_sided = sides != 0; l.jumps = jumps != 0; l.pick = pick == 1; l.steps = pick == 2; l.ages = pick == 3; l.edge_white = white != 0;
    *out = l;
    return true;
}

std::string shape_line(const std::string& mesh, const Shape& shape) {
    std::string line = mesh+'\t'+shape.material+'\t'+std::to_string(shape.corners.size());
    char text[128];
    for (const auto& c : shape.corners) {
        std::snprintf(text,sizeof text,"\t%.5g %.5g %.5g %.4g %.4g %.3g %.3g %.3g",double(c.x),double(c.y),double(c.z),double(c.u),double(c.v),
                      double(c.nx),double(c.ny),double(c.nz));
        line += text;
    }
    return line;
}

bool read_shape(const std::string& line, std::string* mesh, Shape* out) {
    const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t',a+1);
    if (b == std::string::npos || !a) return false;
    Shape s;
    s.material = line.substr(a+1,b-a-1);
    const char* at = line.c_str()+b;
    char* end = nullptr;
    const long n = std::strtol(at,&end,10);
    if (end == at || n < 3 || n%3 || n > 3*4096) return false;
    s.corners.resize(size_t(n));
    for (auto& c : s.corners)
        for (float* f : {&c.x,&c.y,&c.z,&c.u,&c.v,&c.nx,&c.ny,&c.nz}) {
            at = end;
            *f = std::strtof(at,&end);
            if (end == at) return false;
        }
    *mesh = line.substr(0,a);
    *out = std::move(s);
    return true;
}

bool Looks::load(const std::string& file, std::string* error) {
    auto in = amr::vfs::input(file);
    std::string line;
    if (!std::getline(in,line) || (line != "looks 4" && line != "looks 5")) return *error = file + ": not a list of particle looks", false;
    auto table = std::make_shared<Table>();
    while (std::getline(in,line)) {
        if (line.empty() || line[0] == '#') continue;
        std::string material;
        Look look;
        if (!read_look(line,&material,&look)) return *error = file + ": " + line, false;
        table->rows[lower(material)] = look;
    }
    const std::string beside = file.substr(0,file.find_last_of("/\\")+1)+"shapes.tsv";
    if (auto shapes = amr::vfs::input(beside)) {
        if (!std::getline(shapes,line) || line != "shapes 2") return *error = beside + ": not a list of shapes", false;
        while (std::getline(shapes,line)) {
            std::string mesh;
            Shape shape;
            if (!read_shape(line,&mesh,&shape)) return *error = beside + ": " + line.substr(0,80), false;
            table->shapes[lower(mesh)] = std::move(shape);
        }
    }
    all_ = std::move(table);
    return true;
}

size_t Looks::size() const { return all_ ? all_->rows.size() : 0; }
std::shared_ptr<const Look> Looks::find(const std::string& material, const std::string& level) const {
    if (!all_) return nullptr;
    if (!level.empty())
        if (auto own = find(material+'@'+level)) return own;
    const auto found = all_->rows.find(lower(material));
    return found == all_->rows.end() ? nullptr : std::shared_ptr<const Look>(all_,&found->second);
}
std::shared_ptr<const Shape> Looks::shape(const std::string& mesh) const {
    if (!all_) return nullptr;
    const auto found = all_->shapes.find(lower(mesh));
    return found == all_->shapes.end() ? nullptr : std::shared_ptr<const Shape>(all_,&found->second);
}
Looks& looks() {
    static Looks all;
    static const bool asked = [] {  // on the host: ME_PARTICLES=<folder with looks.tsv>
        std::string error;
        if (const char* folder = std::getenv("ME_PARTICLES"))
            if (!all.load(std::string(folder)+"/looks.tsv",&error)) std::fprintf(stderr,"%s\n",error.c_str());
        return true;
    }();
    (void)asked;
    return all;
}

} // namespace amr::particles
