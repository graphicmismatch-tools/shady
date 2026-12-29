#pragma once
#include <algorithm>
#include <cmath>

inline constexpr float kFrontDistance = 1.18f; // a Quad, 1 unit high, fills the view: 0.5 / tan(field of view / 2)

struct OrbitCamera {
    float yaw = 0.7f, pitch = 0.6f, distance = 30;

    void orbit(float dx, float dy) {
        yaw -= dx * 0.008f;
        pitch = std::clamp(pitch + dy * 0.008f, -1.55f, 1.55f);
    }
    void zoom(float wheel) { distance = std::clamp(distance * std::pow(0.88f, wheel), 0.5f, 3000.0f); }

    // Column-major view-projection around the origin; right-handed, Y up, depth 0..1.
    void viewProjection(float aspect, float (&m)[16]) const {
        const float cp = std::cos(pitch), sp = std::sin(pitch), cy = std::cos(yaw), sy = std::sin(yaw);
        const float right[3] = {cy, 0, -sy};
        const float up[3] = {-sp * sy, cp, -sp * cy};
        const float back[3] = {cp * sy, sp, cp * cy};
        const float nearZ = distance * 0.01f, farZ = distance * 10 + 1000;
        const float f = 1 / std::tan(0.4f); // ~46 degree vertical field of view
        const float a = farZ / (nearZ - farZ), b = nearZ * a;
        for (int i = 0; i < 3; ++i) {
            m[i * 4 + 0] = right[i] * f / aspect;
            m[i * 4 + 1] = up[i] * f;
            m[i * 4 + 2] = back[i] * a;
            m[i * 4 + 3] = -back[i];
        }
        m[12] = m[13] = 0;
        m[14] = -distance * a + b;
        m[15] = distance;
    }
};
