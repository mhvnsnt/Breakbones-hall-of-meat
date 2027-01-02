// Host audit: which package names the cooked packages import but are not
// linked, and what those imports are. Usage:
//   amr_import_audit <dir> <Pkg>...
// It links the packages (no instantiation) and walks every import table. An
// import's package is its full path's first component; when that name is not a
// linked package the object came from content this cook does not carry. Rows
// are grouped by package name and import class (Texture2D, Material, ...).
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/linker.h"
#include "core/package.h"

using namespace amr;

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <dir> <Pkg>...\n", argv[0]);
        return 2;
    }
    Linker lk;
    for (int i = 2; i < argc; ++i) {
        std::string err;
        auto p = Package::load_file(std::string(argv[1]) + "/" + argv[i] + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", argv[i], err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    std::set<std::string> loaded;
    for (const auto& p : lk.packages())
        if (p) loaded.insert(p->name());

    std::map<std::string, int> missing;
    std::map<std::string, std::map<std::string, int>> by_class;
    std::map<std::string, std::set<std::string>> users;
    std::set<std::string> missing_paths;
    std::set<std::string> missing_pkg_path;  // (package,path) pairs
    uint64_t total = 0, absent = 0;
    for (const auto& pu : lk.packages()) {
        if (!pu) continue;
        const Package& p = *pu;
        for (size_t i = 0; i < p.imports().size(); ++i) {
            ++total;
            const std::string path = p.path_of(-int32_t(i) - 1);
            const size_t dot = path.find('.');
            const std::string pkg = dot == std::string::npos ? path : path.substr(0, dot);
            if (loaded.count(pkg)) continue;
            ++absent;
            missing_paths.insert(path);
            missing_pkg_path.insert(pkg + "|" + path);
            ++missing[pkg];
            ++by_class[pkg][names().str(p.imports()[i].class_name)];
            users[pkg].insert(p.name());
        }
    }
    std::printf("imports %llu, absent %llu, absent unique paths %zu, package+path %zu, "
                "absent packages %zu\n",
                static_cast<unsigned long long>(total),
                static_cast<unsigned long long>(absent), missing_paths.size(),
                missing_pkg_path.size(), missing.size());
    std::vector<std::pair<std::string, int>> rows(missing.begin(), missing.end());
    std::sort(rows.begin(), rows.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    for (const auto& r : rows) {
        std::string classes;
        for (const auto& c : by_class[r.first]) {
            if (!classes.empty()) classes += ",";
            classes += c.first + ":" + std::to_string(c.second);
        }
        std::printf("%-34s %6d  %s\n", r.first.c_str(), r.second, classes.c_str());
    }
    return 0;
}
