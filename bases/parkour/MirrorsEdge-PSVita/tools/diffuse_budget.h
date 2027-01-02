#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace amr::diffuse {
struct Image { uint64_t sets; uint32_t bytes; };
struct Step {
    std::string from, to;
    int target;
    uint32_t before, after;
    double avoided, pixels;
    double score() const { return avoided * pixels / (after - before); }
};

template<class Fits>
std::vector<Step> select(std::vector<Step> steps, std::map<std::string,Image> images, Fits fits) {
    std::stable_sort(steps.begin(),steps.end(),[](const Step& a,const Step& b) {
        return a.score() > b.score();
    });
    std::vector<Step> result;
    while (true) {
        // Only a resident source can be promoted. Reconsider 512 after each 256.
        auto next = std::find_if(steps.begin(),steps.end(),[&](const Step& s) {
            return images.count(s.from) && images.at(s.from).bytes == s.before;
        });
        if (next == steps.end()) break;
        Step s = *next;
        steps.erase(next);
        auto trial = images;
        const auto mask = trial.at(s.from).sets;
        trial.erase(s.from);
        auto& dst = trial[s.to];
        if (dst.bytes && dst.bytes != s.after) continue;
        dst.sets |= mask;
        dst.bytes = s.after;
        if (fits(trial)) {
            images.swap(trial);
            result.push_back(s);
        }
    }
    return result;
}
}
