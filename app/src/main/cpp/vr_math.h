#pragma once

#include <cmath>
#include <cstring>
#include <openxr/openxr.h>

namespace vr {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDoomScale = 1.0f / 32.0f; // 32 Doom units = 1.0 meter (player height 56 = 1.75m)
constexpr float kFixedToFloat = 1.0f / 65536.0f;

struct Vec2 {
    float x = 0.0f, y = 0.0f;
};

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;

    Vec3() = default;
    Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}

    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3 operator-() const { return {-x, -y, -z}; }
};

inline float Dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

inline float Length(const Vec3& v) {
    return std::sqrt(Dot(v, v));
}

inline Vec3 Normalize(const Vec3& v) {
    float len = Length(v);
    if (len < 1e-6f) return {0.0f, 0.0f, -1.0f};
    return v * (1.0f / len);
}

struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;

    static Quat FromXr(const XrQuaternionf& q) {
        return {q.x, q.y, q.z, q.w};
    }

    static Quat FromAxisAngle(const Vec3& axis, float rad) {
        Vec3 a = Normalize(axis);
        float half = rad * 0.5f;
        float s = std::sin(half);
        return {a.x * s, a.y * s, a.z * s, std::cos(half)};
    }

    Quat Conjugate() const { return {-x, -y, -z, w}; }

    Quat operator*(const Quat& b) const {
        return {
            w * b.x + x * b.w + y * b.z - z * b.y,
            w * b.y - x * b.z + y * b.w + z * b.x,
            w * b.z + x * b.y - y * b.x + z * b.w,
            w * b.w - x * b.x - y * b.y - z * b.z
        };
    }

    Vec3 Rotate(const Vec3& v) const {
        Vec3 qv{x, y, z};
        Vec3 t = Cross(qv, v) * 2.0f;
        return v + t * w + Cross(qv, t);
    }
};

// Column-major 4x4 matrix (OpenGL ES convention)
struct Mat4 {
    float m[16];

    static Mat4 Identity() {
        Mat4 r{};
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
        return r;
    }

    static Mat4 Translation(const Vec3& t) {
        Mat4 r = Identity();
        r.m[12] = t.x;
        r.m[13] = t.y;
        r.m[14] = t.z;
        return r;
    }

    static Mat4 Scale(const Vec3& s) {
        Mat4 r{};
        r.m[0] = s.x;
        r.m[5] = s.y;
        r.m[10] = s.z;
        r.m[15] = 1.0f;
        return r;
    }

    static Mat4 FromQuat(const Quat& q) {
        float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
        float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
        float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

        Mat4 r = Identity();
        r.m[0] = 1.0f - 2.0f * (yy + zz);
        r.m[1] = 2.0f * (xy + wz);
        r.m[2] = 2.0f * (xz - wy);

        r.m[4] = 2.0f * (xy - wz);
        r.m[5] = 1.0f - 2.0f * (xx + zz);
        r.m[6] = 2.0f * (yz + wx);

        r.m[8] = 2.0f * (xz + wy);
        r.m[9] = 2.0f * (yz - wx);
        r.m[10] = 1.0f - 2.0f * (xx + yy);
        return r;
    }

    static Mat4 FromPose(const Vec3& pos, const Quat& rot) {
        Mat4 r = FromQuat(rot);
        r.m[12] = pos.x;
        r.m[13] = pos.y;
        r.m[14] = pos.z;
        return r;
    }

    static Mat4 FromPoseInverse(const Vec3& pos, const Quat& rot) {
        Quat invRot = rot.Conjugate();
        Mat4 r = FromQuat(invRot);
        Vec3 invPos = invRot.Rotate(-pos);
        r.m[12] = invPos.x;
        r.m[13] = invPos.y;
        r.m[14] = invPos.z;
        return r;
    }

    static Mat4 FromOpenXRFov(const XrFovf& fov, float nearZ, float farZ) {
        const float tanLeft = std::tan(fov.angleLeft);
        const float tanRight = std::tan(fov.angleRight);
        const float tanDown = std::tan(fov.angleDown);
        const float tanUp = std::tan(fov.angleUp);

        const float tanWidth = tanRight - tanLeft;
        const float tanHeight = tanUp - tanDown;

        Mat4 r{};
        r.m[0] = 2.0f / tanWidth;
        r.m[5] = 2.0f / tanHeight;
        r.m[8] = (tanRight + tanLeft) / tanWidth;
        r.m[9] = (tanUp + tanDown) / tanHeight;
        r.m[10] = -(farZ + nearZ) / (farZ - nearZ);
        r.m[11] = -1.0f;
        r.m[14] = -(2.0f * farZ * nearZ) / (farZ - nearZ);
        return r;
    }

    Mat4 operator*(const Mat4& b) const {
        Mat4 r{};
        for (int c = 0; c < 4; ++c) {
            for (int row = 0; row < 4; ++row) {
                r.m[c * 4 + row] =
                    m[0 * 4 + row] * b.m[c * 4 + 0] +
                    m[1 * 4 + row] * b.m[c * 4 + 1] +
                    m[2 * 4 + row] * b.m[c * 4 + 2] +
                    m[3 * 4 + row] * b.m[c * 4 + 3];
            }
        }
        return r;
    }
};

// Coordinate conversion between Doom (X east, Y north, Z up) and OpenGL (X east, Y up, Z south)
inline Vec3 DoomToGL(float dx, float dy, float dz) {
    return {dx * kDoomScale, dz * kDoomScale, -dy * kDoomScale};
}

// Convert OpenGL horizontal forward direction (x, z) to Doom angle_t (0 = +X, ANG90 = +Y/-Z)
inline uint32_t GLDirToDoomAngle(float gx, float gz) {
    // Doom (dx, dy) = (gx, -gz)
    float rad = std::atan2(-gz, gx);
    if (rad < 0.0f) rad += 2.0f * kPi;
    double norm = static_cast<double>(rad) / (2.0 * static_cast<double>(kPi));
    return static_cast<uint32_t>(norm * 4294967296.0);
}

// Extract yaw angle (radians around +Y, 0 = -Z) from quaternion
inline float QuatYaw(const Quat& q) {
    Vec3 fwd = q.Rotate({0.0f, 0.0f, -1.0f});
    return std::atan2(-fwd.x, -fwd.z);
}

} // namespace vr
