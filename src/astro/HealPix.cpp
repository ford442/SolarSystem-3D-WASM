#include "HealPix.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace HealPix {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kHalfPi = kPi / 2.0;
// Face layout of the base resolution (healpix_base.cc jrll / jpll).
constexpr int kJrll[12] = {2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4};
constexpr int kJpll[12] = {1, 3, 5, 7, 0, 2, 4, 6, 1, 3, 5, 7};

/** Interleave the low 32 bits of `v` with zeros: bit i goes to bit 2i. */
std::uint64_t SpreadBits(std::uint64_t v) {
    v &= 0xffffffffull;
    v = (v | (v << 16)) & 0x0000ffff0000ffffull;
    v = (v | (v << 8)) & 0x00ff00ff00ff00ffull;
    v = (v | (v << 4)) & 0x0f0f0f0f0f0f0f0full;
    v = (v | (v << 2)) & 0x3333333333333333ull;
    v = (v | (v << 1)) & 0x5555555555555555ull;
    return v;
}

std::uint64_t CompressBits(std::uint64_t v) {
    v &= 0x5555555555555555ull;
    v = (v | (v >> 1)) & 0x3333333333333333ull;
    v = (v | (v >> 2)) & 0x0f0f0f0f0f0f0f0full;
    v = (v | (v >> 4)) & 0x00ff00ff00ff00ffull;
    v = (v | (v >> 8)) & 0x0000ffff0000ffffull;
    v = (v | (v >> 16)) & 0x00000000ffffffffull;
    return v;
}

void PixToXyf(int order, std::int64_t pix, int& ix, int& iy, int& face) {
    const std::int64_t perFace = 1ll << (2 * order);
    face = static_cast<int>(pix / perFace);
    const std::uint64_t local = static_cast<std::uint64_t>(pix - face * perFace);
    ix = static_cast<int>(CompressBits(local));
    iy = static_cast<int>(CompressBits(local >> 1));
}

/** healpix_base xyf2loc: (x, y) in face units [0, 1]. */
glm::dvec3 XyfToVec(double x, double y, int face) {
    const double jr = kJrll[face] - x - y;
    double nr = 1.0;
    double z = 0.0;
    if (jr < 1.0) {
        nr = jr;
        z = 1.0 - nr * nr / 3.0;
    } else if (jr > 3.0) {
        nr = 4.0 - jr;
        z = nr * nr / 3.0 - 1.0;
    } else {
        z = (2.0 - jr) * 2.0 / 3.0;
    }
    double tmp = kJpll[face] * nr + x - y;
    if (tmp < 0.0) {
        tmp += 8.0;
    }
    if (tmp >= 8.0) {
        tmp -= 8.0;
    }
    const double phi = nr < 1e-15 ? 0.0 : (0.5 * kHalfPi * tmp) / nr;
    const double sinTheta = std::sqrt(std::max(0.0, (1.0 - z) * (1.0 + z)));
    return {sinTheta * std::cos(phi), sinTheta * std::sin(phi), z};
}

} // namespace

std::int64_t AngToPix(int order, double z, double phi) {
    order = std::clamp(order, 0, kMaxOrder);
    const std::int64_t nside = 1ll << order;
    z = std::clamp(z, -1.0, 1.0);
    const double za = std::abs(z);
    double tt = std::fmod(phi / kHalfPi, 4.0);
    if (tt < 0.0) {
        tt += 4.0;
    }
    int face = 0;
    std::int64_t ix = 0;
    std::int64_t iy = 0;
    if (za <= 2.0 / 3.0) {
        const double temp1 = static_cast<double>(nside) * (0.5 + tt);
        const double temp2 = static_cast<double>(nside) * (z * 0.75);
        const std::int64_t jp = static_cast<std::int64_t>(temp1 - temp2);
        const std::int64_t jm = static_cast<std::int64_t>(temp1 + temp2);
        const std::int64_t ifp = jp >> order;
        const std::int64_t ifm = jm >> order;
        face = static_cast<int>(ifp == ifm ? (ifp | 4) : (ifp < ifm ? ifp : ifm + 8));
        ix = jm & (nside - 1);
        iy = nside - (jp & (nside - 1)) - 1;
    } else {
        const int ntt = std::min(3, static_cast<int>(tt));
        const double tp = tt - ntt;
        const double tmp = static_cast<double>(nside) * std::sqrt(3.0 * (1.0 - za));
        std::int64_t jp = static_cast<std::int64_t>(tp * tmp);
        std::int64_t jm = static_cast<std::int64_t>((1.0 - tp) * tmp);
        jp = std::min(jp, nside - 1);
        jm = std::min(jm, nside - 1);
        if (z >= 0.0) {
            face = ntt;
            ix = nside - jm - 1;
            iy = nside - jp - 1;
        } else {
            face = ntt + 8;
            ix = jp;
            iy = jm;
        }
    }
    return (static_cast<std::int64_t>(face) << (2 * order)) +
           static_cast<std::int64_t>(SpreadBits(static_cast<std::uint64_t>(ix)) |
                                     (SpreadBits(static_cast<std::uint64_t>(iy)) << 1));
}

std::int64_t VecToPix(int order, const glm::dvec3& direction) {
    const double length = glm::length(direction);
    if (!(length > 0.0)) {
        return 0;
    }
    return AngToPix(order, direction.z / length, std::atan2(direction.y, direction.x));
}

glm::dvec3 PixPointToVec(int order, std::int64_t pix, double fx, double fy) {
    order = std::clamp(order, 0, kMaxOrder);
    pix = std::clamp<std::int64_t>(pix, 0, PixelCount(order) - 1);
    int ix = 0;
    int iy = 0;
    int face = 0;
    PixToXyf(order, pix, ix, iy, face);
    const double nside = static_cast<double>(1ll << order);
    return XyfToVec((ix + fx) / nside, (iy + fy) / nside, face);
}

glm::dvec3 PixToVec(int order, std::int64_t pix) {
    return PixPointToVec(order, pix, 0.5, 0.5);
}

double PixelBoundingRadius(int order, std::int64_t pix) {
    const glm::dvec3 centre = PixToVec(order, pix);
    double largest = 0.0;
    constexpr int kSteps = 8;
    for (int i = 0; i <= kSteps; ++i) {
        const double t = static_cast<double>(i) / kSteps;
        const glm::dvec3 edge[4] = {PixPointToVec(order, pix, t, 0.0), PixPointToVec(order, pix, t, 1.0),
                                    PixPointToVec(order, pix, 0.0, t), PixPointToVec(order, pix, 1.0, t)};
        for (const glm::dvec3& point : edge) {
            largest = std::max(largest, std::acos(std::clamp(glm::dot(centre, point), -1.0, 1.0)));
        }
    }
    return largest * 1.01;
}

} // namespace HealPix
