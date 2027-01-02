#pragma once
#include <string>

namespace amr::vita {
class Sp00CelesteFallback {
public:
    explicit Sp00CelesteFallback(const std::string& dir);
    ~Sp00CelesteFallback();
    Sp00CelesteFallback(const Sp00CelesteFallback&) = delete;
    Sp00CelesteFallback& operator=(const Sp00CelesteFallback&) = delete;
private:
    Sp00CelesteFallback() = default;
    bool mounted_ = false;
    std::string path_;
};
}
