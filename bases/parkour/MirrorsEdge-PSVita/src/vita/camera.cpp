#include "vita/camera.h"

#include <cmath>
#include <cstring>

namespace amr {
namespace vita {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kPlayerStartX = 36633.0f;
constexpr float kPlayerStartY = 2159.0f;
constexpr float kPlayerStartZ = 116785.54f;
constexpr int kPlayerStartYaw = -18944;  // UE rotator units, about -104.06 degrees

void mul4x4(const float a[16], const float b[16], float out[16]) {
    float r[16];
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            r[row * 4 + col] = a[row * 4 + 0] * b[0 * 4 + col] +
                               a[row * 4 + 1] * b[1 * 4 + col] +
                               a[row * 4 + 2] * b[2 * 4 + col] +
                               a[row * 4 + 3] * b[3 * 4 + col];
        }
    }
    std::memcpy(out, r, sizeof r);
}

}  // namespace

void camera_at_player_start(Camera* camera) {
    camera->x = kPlayerStartX;
    camera->y = kPlayerStartY;
    camera->z = kPlayerStartZ;
    camera->yaw = ue_rotator_to_radians(kPlayerStartYaw);
    camera->pitch = 0.0f;
    camera->roll = 0.0f;
}

void camera_look(Camera* camera, float dyaw, float dpitch) {
    camera->yaw += dyaw;
    camera->pitch += dpitch;
    const float limit = 89.0f * kPi / 180.0f;
    if (camera->pitch > limit) camera->pitch = limit;
    if (camera->pitch < -limit) camera->pitch = -limit;
}

void camera_move(Camera* camera, float forward, float strafe, float up, float dt,
                 float speed) {
    if (dt <= 0.0f) return;
    const float cp = std::cos(camera->pitch);
    const float sp = std::sin(camera->pitch);
    const float cy = std::cos(camera->yaw);
    const float sy = std::sin(camera->yaw);
    // Forward includes pitch; strafe stays horizontal so the horizon does not
    // bank when looking up or down.
    const float fx = cy * cp, fy = sy * cp, fz = sp;
    const float rx = -sy, ry = cy;
    const float step = speed * dt;
    camera->x += (fx * forward + rx * strafe) * step;
    camera->y += (fy * forward + ry * strafe) * step;
    camera->z += (fz * forward + up) * step;
}

Vec3 camera_offset_position(const Vec3& pivot, float yaw, float pitch, float back, float right,
                            float up) {
    const float cp = std::cos(pitch);
    const float sp = std::sin(pitch);
    const float cy = std::cos(yaw);
    const float sy = std::sin(yaw);
    const float fx = cy * cp, fy = sy * cp, fz = sp;
    const float rx = -sy, ry = cy;
    const float ux = fy * 0.0f - fz * ry;  // cross(forward, right), right has z = 0
    const float uy = fz * rx - fx * 0.0f;
    const float uz = fx * ry - fy * rx;
    return Vec3{pivot.x - fx * back + rx * right + ux * up,
                pivot.y - fy * back + ry * right + uy * up,
                pivot.z - fz * back + uz * up};
}

float camera_vertical_fov(float horizontal_degrees, float aspect) {
    const float kPi = 3.14159265358979323846f;
    if (!(aspect > 0.0f)) return 60.0f * kPi / 180.0f;
    const float half_h = horizontal_degrees * 0.5f * kPi / 180.0f;
    return 2.0f * std::atan(std::tan(half_h) / aspect);
}

void camera_set_view(Camera& camera, Vec3 location, Rot3 rotation, float horizontal_degrees, float aspect) {
    camera.x = location.x;
    camera.y = location.y;
    camera.z = location.z;
    camera.yaw = ue_rotator_to_radians(rotation.yaw);
    camera.pitch = ue_rotator_to_radians(rotation.pitch);
    camera.roll = ue_rotator_to_radians(rotation.roll);
    camera.fov_y = camera_vertical_fov(horizontal_degrees, aspect);
}

void camera_view_projection(const Camera& camera, float aspect, float out[16]) {
    const auto [fwd, right, up] = camera_axes(camera);
    const auto dot_eye = [&](Vec3 v) { return v.x * camera.x + v.y * camera.y + v.z * camera.z; };

    // Row-vector view matrix: the transpose of the usual column-vector view
    // matrix, so the camera basis sits in the columns of the stored rows.
    float view[16] = {
        right.x, up.x, -fwd.x, 0,
        right.y, up.y, -fwd.y, 0,
        right.z, up.z, -fwd.z, 0,
        -dot_eye(right), -dot_eye(up), dot_eye(fwd), 1,
    };

    const float f = 1.0f / std::tan(camera.fov_y * 0.5f);
    const float n = camera.znear, far = camera.zfar;
    const float zscale = -(far + n) / (far - n);
    const float ztrans = -2.0f * far * n / (far - n);
    // Row-major projection for row vectors, OpenGL depth range. Column 3 of
    // rows 2/3 carries the perspective divide: w_clip = -z_view and
    // z_clip = z_view * zscale + ztrans.
    float proj[16] = {
        f / aspect, 0, 0, 0,
        0, f, 0, 0,
        0, 0, zscale, -1,
        0, 0, ztrans, 0,
    };
    mul4x4(view, proj, out);
}

}  // namespace vita
}  // namespace amr
