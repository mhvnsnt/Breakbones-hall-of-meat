#include "run.h"

#include <algorithm>
#include <cstring>
#include <memory>

namespace run {

bool World::load(const char* path, void* (*allocate)(size_t)) {
    std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(path, "rb"), std::fclose);
    auto read = [&](void* ptr, size_t n) { return ptr && std::fread(ptr, 1, n, file.get()) == n; };
    char magic[4];
    Terrain& t = terrain;
    if (!file || !read(magic, 4) || std::memcmp(magic, "MRR1", 4) ||
        !read(&t.width, 4) || !read(&t.height, 4) || !read(&t.left, 4) ||
        !read(&t.top, 4) || !read(&t.cell, 4) || t.width != 960 || t.height != 900 ||
        t.left != -5600 || t.top != -9000 || t.cell != 10) return false;
    t.heights.resize(t.width * t.height);
    unsigned count;
    if (!read(t.heights.data(), t.heights.size() * 4) || !read(&count, 4) ||
        !count || count > 512) return false;
    batches.resize(count);
    unsigned vertices = 0, texels = 0;
    for (auto& b : batches) {
        if (!read(&b.width, 4) || !read(&b.height, 4) || !read(&b.count, 4) ||
            b.width < 8 || b.width > 1024 || b.height < 1 || b.height > 1024 ||
            (b.width & (b.width - 1)) || (b.height & (b.height - 1)) ||
            !b.count || b.count > 65535 || b.count % 3) return false;
        vertices += b.count;
        texels += b.width * b.height;
        if (vertices > 212645 * 3 || texels > 8 * 1024 * 1024) return false;
        size_t bytes = b.width * b.height * 4;
        b.pixels = static_cast<uint32_t*>(allocate(bytes));
        b.vertices = static_cast<Vertex*>(allocate(b.count * sizeof(Vertex)));
        if (!read(b.pixels, bytes) || !read(b.vertices, b.count * sizeof(Vertex))) return false;
    }
    return vertices == 212645 * 3 && std::fgetc(file.get()) == EOF && !std::ferror(file.get());
}

float Terrain::sample(float x, float y) const {
    if (x >= hurdleLo.x && x <= hurdleHi.x && y >= hurdleLo.y && y <= hurdleHi.y)
        return hurdleHi.z;
    if (x < left || y < top || x >= left + width * cell || y >= top + height * cell)
        return -10000;
    return heights[int((y - top) / cell) * width + int((x - left) / cell)];
}

float Terrain::floor(Vec p) const {
    float h = sample(p.x, p.y);
    for (float d : {-16.f, 16.f}) {
        h = std::max(h, sample(p.x + d, p.y));
        h = std::max(h, sample(p.x, p.y + d));
    }
    return h;
}

Player::Player() { spawn(); }

void Player::spawn() {
    pos = route[gate].feet;
    yaw = route[gate].yaw;
    pitch = -0.16f;
    velocity = {};
    stride = roll = landing = grace = queued = wallTime = vaultTime = 0;
    grounded = true;
    wall = false;
}

void Player::step(const Terrain& terrain, Input in) {
    if (in.restart) { *this = Player(); return; }
    if (gate == finish) return;
    if (in.retry) { spawn(); return; }
    yaw += in.turn * tick;
    pitch = std::clamp(pitch + in.tilt * tick, -1.37f, 1.37f);
    if (in.aim) {
        Vec to = route[gate + 1].feet - pos;
        // Keep facing down the approach while passing above a gate.
        const float heading = !grounded && to.x * to.x + to.y * to.y < 230 * 230
                                  ? route[gate].yaw : std::atan2(to.y, to.x);
        const float error = std::remainder(heading - yaw, 4 * halfPi);
        yaw += std::clamp(error, -9 * tick, 9 * tick);
        float targetPitch = gate == 1 ? -0.42f : -0.18f;
        pitch += (targetPitch - pitch) * (9 * tick);
    }
    const Vec forward{std::cos(yaw), std::sin(yaw), 0}, right{-forward.y, forward.x, 0};
    Vec wish = forward * in.forward + right * in.side;
    if (wish.length() > 1) wish = wish * (1 / wish.length());
    started |= wish.length() > 0 || in.jump;
    if (started) ++ticks;

    queued = in.jump && !held ? 0.13f : queued - tick;
    held = in.jump;
    grace = grounded ? 0.1f : grace - tick;
    vaultTime = std::max(0.f, vaultTime - tick);
    if (queued > 0 && grace > 0) {
        velocity.z = 735;
        queued = grace = 0;
        grounded = false;
        ++jumps;
    }
    Vec horizontal{velocity.x, velocity.y, 0};
    Vec change = wish * 1020 - horizontal;
    const float accel = grounded ? 4200 : (wish.length() > 0 ? 1240 : 60);
    horizontal = horizontal + change * std::min(1.f, accel * tick / std::max(0.001f, change.length()));
    velocity.x = horizontal.x;
    velocity.y = horizontal.y;

    // Axis-separated sweeps: at most 8.5 units per tick on a 10-unit grid.
    // Holding jump at a low lip turns the jump into a climb and push-off.
    wall = false;
    float bank = 0;
    bool climbing = false;
    for (int axis = 0; axis < 2; ++axis) {
        Vec next = pos;
        float& speed = axis ? velocity.y : velocity.x;
        (axis ? next.y : next.x) += speed * tick;
        const float rise = terrain.floor(next) - pos.z;
        if (rise <= (grounded ? 40 : 0)) {
            pos = next;
        } else if (in.jump && rise <= 315 && velocity.z > -400 && wish.dot(horizontal) > 0) {
            climbing = true;
            if (vaultTime <= 0) ++vaults;
            vaultTime = 0.22f;
            velocity.z = std::max(velocity.z, 680.f);
            grounded = false;
            grace = 0;
        } else {
            speed = 0;
        }
    }
    // Settle on the far side of a fence. Preserve the push-off at a gap.
    if (!climbing && vaultTime > 0 && velocity.z > 150 &&
        terrain.floor(pos + wish * 180) > pos.z - 370)
        velocity.z = 150;
    if (grounded) wallTime = 0;
    if (!grounded && in.jump && in.forward > 0.5f && speed() > 540 && wallTime < 0.48f) {
        for (float sign : {-1.f, 1.f}) {
            const Vec side = pos + right * (sign * 46);
            if (terrain.floor(side) > pos.z + 120) {
                wall = true;
                wallTime += tick;
                bank = sign * 0.16f;
                break;
            }
        }
    }
    roll += (bank - in.side * 0.035f - roll) * (12 * tick);
    velocity.z -= (wall ? 320 : 1450) * tick;
    if (wall) velocity.z = std::max(velocity.z, -100.f);
    pos.z += velocity.z * tick;
    const float ground = terrain.floor(pos);
    const bool contact = pos.z <= ground + (grounded ? 40 : 0);
    if (contact) {
        if (!grounded) landing = std::min(21.f, -velocity.z * 0.016f);
        pos.z = ground;
        velocity.z = 0;
        stride += speed() * tick / 78;
    }
    grounded = contact;
    landing *= 0.91f;
    if (pos.z < std::min(route[gate].feet.z, route[gate + 1].feet.z) - 460) {
        ++falls;
        spawn();
    } else if (grounded) {
        Vec to = route[gate + 1].feet - pos;
        if (std::abs(to.z) < 180 && to.x * to.x + to.y * to.y < 230 * 230) ++gate;
    }
}

}  // namespace run
