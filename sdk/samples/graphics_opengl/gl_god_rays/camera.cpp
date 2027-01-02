// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The camera (camera.hpp).

#include "camera.hpp"

#include <GL/gl.h>
#include <cmath>

namespace god_rays {

using xodk::math::Matrix4;
using xodk::math::Vector2;
using xodk::math::Vector3;

namespace {

constexpr float NEAR_DISTANCE = 0.3f;
constexpr float FAR_DISTANCE = 500.0f;
constexpr float SUN_AZIMUTH = 0.10f;    // radians to the right of -z
constexpr float SUN_ELEVATION = 0.235f;  // radians above the horizon

// Whether a sphere is in the frustum of view.
bool IsInFrustum(const Matrix4 &view, Vector3 center, float radius)
{
    Vector3 seen = xodk::math::TransformPoint(view, center);
    // The frustum's sides lean outwards: they are farther from the axis than radius.
    float reach = radius * 1.3f;
    return -seen.z > -radius && std::abs(seen.x) < -seen.z * HALF_WIDTH + reach && std::abs(seen.y) < -seen.z * HALF_HEIGHT + reach;
}

}  // namespace

Camera MakePathCamera(float seconds)
{
    Vector3 eye{1.5f * std::sin(seconds * 0.17f), 1.55f + 0.12f * std::sin(seconds * 0.23f), 3.4f - 1.4f * std::sin(seconds * 0.11f)};
    Vector3 target{0.9f + 0.5f * std::sin(seconds * 0.13f), 3.1f, -24.0f};
    return Camera{eye, xodk::math::MakeLookAt(eye, target, Vector3{0.0f, 1.0f, 0.0f})};
}

bool IsEverVisible(Vector3 place, float radius)
{
    // The path stays inside this box of eyes and targets: what none of its corners sees is never seen.
    for (int corner = 0; corner < 16; corner++) {
        auto pick = [&](int bit, float low, float high) {
            return ((corner >> bit) & 1) != 0 ? high : low;
        };
        Vector3 eye{pick(0, -1.5f, 1.5f), 1.55f, pick(1, 2.0f, 4.8f)};
        Matrix4 view = xodk::math::MakeLookAt(eye, Vector3{pick(2, 0.4f, 1.4f), pick(3, 3.0f, 3.2f), -24.0f}, Vector3{0.0f, 1.0f, 0.0f});
        if (IsInFrustum(view, place, radius))
            return true;
    }
    return false;
}

bool IsInView(const Camera &camera, Vector3 center, float radius)
{
    return IsInFrustum(camera.view, center, radius);
}

Vector3 GetSunDirection()
{
    return Vector3{std::sin(SUN_AZIMUTH) * std::cos(SUN_ELEVATION), std::sin(SUN_ELEVATION), -std::cos(SUN_AZIMUTH) * std::cos(SUN_ELEVATION)};
}

Vector2 ProjectSun(const Camera &camera)
{
    Vector3 eye = xodk::math::TransformPoint(camera.view, camera.eye + GetSunDirection());
    return Vector2{0.5f + 0.5f * eye.x / (-eye.z * HALF_WIDTH), 0.5f + 0.5f * eye.y / (-eye.z * HALF_HEIGHT)};
}

void LoadCamera(const Camera &camera)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    constexpr float RIGHT = HALF_WIDTH * NEAR_DISTANCE;
    constexpr float TOP = HALF_HEIGHT * NEAR_DISTANCE;
    glFrustum(-RIGHT, RIGHT, -TOP, TOP, NEAR_DISTANCE, FAR_DISTANCE);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(camera.view.Data());
}

}  // namespace god_rays
