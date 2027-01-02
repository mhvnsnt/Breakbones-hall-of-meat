#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

namespace amr::vita {

// menu_pictures.flag, for a trial without a picture link: one picture a second after a page of the real menus has opened. It hears the
// notes of the menus; a page that closes before that, or gives way to the next one, has none.
class MenuPictures {
public:
    static constexpr int kMost = 60;  // 1.5 MB each
    void hear(const std::string& note, uint64_t now_us) {
        static const std::string open = "real menu page open: ", closed = "real menu page closed: ";
        if (note.compare(0, open.size(), open) == 0) page_ = note.substr(open.size()), due_us_ = now_us + 1000000;
        else if (note.compare(0, closed.size(), closed) == 0 && note.substr(closed.size()) == page_) page_.clear();
    }
    // The name of the file, once, when it is time.
    std::string take(uint64_t now_us) {
        if (page_.empty() || now_us < due_us_ || taken_ >= kMost) return {};
        char number[24];
        std::snprintf(number, sizeof number, "menu-%02d-", ++taken_);
        auto name = number + page_ + ".ppm";
        page_.clear();
        return name;
    }

private:
    std::string page_;
    uint64_t due_us_ = 0;
    int taken_ = 0;
};
// Null without the file.
inline MenuPictures* menu_pictures = nullptr;

}  // namespace amr::vita
