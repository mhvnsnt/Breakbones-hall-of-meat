#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace run {

struct Vec {
    float x, y, z;
    Vec operator+(Vec v) const { return {x + v.x, y + v.y, z + v.z}; }
    Vec operator-(Vec v) const { return {x - v.x, y - v.y, z - v.z}; }
    Vec operator*(float s) const { return {x * s, y * s, z * s}; }
    float dot(Vec v) const { return x * v.x + y * v.y + z * v.z; }
    float length() const { return std::sqrt(dot(*this)); }
};

struct Vertex {
    Vec pos;
    float u, v;
    uint32_t color;
};
static_assert(sizeof(Vertex) == 24, "MRR1 vertex stride");

struct Terrain {
    unsigned width, height;
    float left, top, cell;
    std::vector<float> heights;
    float sample(float x, float y) const;
    float floor(Vec p) const;
};

// Pointers are owned by the platform's arena for the lifetime of the run.
struct Batch {
    unsigned width, height, count;
    uint32_t* pixels;
    Vertex* vertices;
};

struct World {
    Terrain terrain;
    std::vector<Batch> batches;
    bool load(const char* path, void* (*allocate)(size_t));
};

struct Gate {
    Vec feet;
    float yaw;
};
constexpr float halfPi = 1.570796327f;
constexpr Gate route[] = {
    {{2310, -1500, 4992}, -halfPi},
    {{2310, -3610, 4996}, -halfPi},
    {{2310, -6460, 4224}, 2 * halfPi},
    {{ 320, -6460, 4224}, 2 * halfPi},
    {{-1720, -6460, 4224}, 2 * halfPi},
    {{-3820, -6460, 4224}, halfPi},
    {{-3820, -4620, 3872}, halfPi},
};
constexpr int finish = sizeof(route) / sizeof(Gate) - 1;
constexpr Vec hurdleLo{1930, -2830, 4992}, hurdleHi{2690, -2760, 5104};
constexpr float tick = 1.f / 120;

struct Input {
    float forward = 0, side = 0, turn = 0, tilt = 0;
    bool jump = false, restart = false, retry = false, aim = false;
};

struct Player {
    Vec pos{}, velocity{};
    float yaw = 0, pitch = 0, stride = 0, roll = 0, landing = 0;
    float grace = 0, queued = 0, wallTime = 0, vaultTime = 0;
    int gate = 0, falls = 0, ticks = 0, jumps = 0, vaults = 0;
    bool grounded = true, started = false, held = false, wall = false;
    Player();
    void spawn();
    void step(const Terrain& terrain, Input input);
    float speed() const { return std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y); }
};

bool testCourse(const Terrain& terrain);
Input courseInput(const Player& p);

}  // namespace run
