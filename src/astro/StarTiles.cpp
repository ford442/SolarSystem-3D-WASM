#include "StarTiles.h"

#include "../core/Json.h"
#include "HealPix.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace StarTiles {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr char kMagic[4] = {'S', 'S', 'S', 'T'};
// Closer than this the viewer is "at" the star (a host star in the field, or the Sun's own entry).
constexpr double kMinDistancePc = 0.002;

template <class T>
T ReadAt(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(T));
    return value;
}

template <class T>
void WriteAt(std::vector<std::uint8_t>& bytes, std::size_t offset, const T& value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

} // namespace

Star Decode(const Record& r) {
    Star s;
    s.raDeg = static_cast<double>(r.ra) / 4294967296.0 * 360.0;
    s.decDeg = static_cast<double>(r.dec) / 2147483647.0 * 90.0;
    s.parallaxMas = r.parallax / 50.0;
    s.g = r.g / 1000.0;
    s.bpRp = (r.flags & kFlagNoColour) ? kSunBpRp : r.bpRp / 1000.0;
    s.flags = r.flags;
    return s;
}

Record Encode(const Star& s) {
    Record r;
    double ra = std::fmod(s.raDeg, 360.0);
    if (ra < 0.0) {
        ra += 360.0;
    }
    const double raUnits = std::round(ra / 360.0 * 4294967296.0);
    r.ra = static_cast<std::uint32_t>(raUnits >= 4294967296.0 ? 0.0 : raUnits);
    r.dec = static_cast<std::int32_t>(std::round(std::clamp(s.decDeg, -90.0, 90.0) / 90.0 * 2147483647.0));
    r.parallax = static_cast<std::uint16_t>(std::clamp(std::round(s.parallaxMas * 50.0), 0.0, 65535.0));
    r.g = static_cast<std::int16_t>(std::clamp(std::round(s.g * 1000.0), -32768.0, 32767.0));
    r.bpRp = static_cast<std::int16_t>(std::clamp(std::round(s.bpRp * 1000.0), -32768.0, 32767.0));
    r.flags = s.flags;
    return r;
}

glm::dvec3 Direction(double raDeg, double decDeg) {
    const double ra = raDeg * kDegToRad;
    const double dec = decDeg * kDegToRad;
    return {std::cos(dec) * std::cos(ra), std::cos(dec) * std::sin(ra), std::sin(dec)};
}

glm::dvec3 EquatorialToScene(const glm::dvec3& q) {
    const double eps = kObliquityJ2000Deg * kDegToRad;
    const double c = std::cos(eps);
    const double s = std::sin(eps);
    const double xe = q.x;
    const double ye = c * q.y + s * q.z;
    const double ze = -s * q.y + c * q.z;
    return {xe, ze, ye};
}

glm::dvec3 SceneToEquatorial(const glm::dvec3& p) {
    const double eps = kObliquityJ2000Deg * kDegToRad;
    const double c = std::cos(eps);
    const double s = std::sin(eps);
    const double xe = p.x;
    const double ye = p.z;
    const double ze = p.y;
    return {xe, c * ye - s * ze, s * ye + c * ze};
}

Apparent Reproject(const Star& star, const glm::dvec3& viewerPc) {
    Apparent out;
    const glm::dvec3 dir = Direction(star.raDeg, star.decDeg);
    if (!(star.parallaxMas > 0.0)) {
        out.direction = dir;
        out.g = star.g;
        return out;
    }
    const double distance = 1000.0 / star.parallaxMas;
    const glm::dvec3 relative = dir * distance - viewerPc;
    const double newDistance = glm::length(relative);
    if (newDistance < kMinDistancePc) {
        out.visible = false;
        out.direction = dir;
        out.g = star.g;
        return out;
    }
    out.direction = relative / newDistance;
    out.g = star.g + 5.0 * std::log10(newDistance / distance);
    out.distancePc = newDistance;
    return out;
}

Star SunSeenFrom(const glm::dvec3& viewerPc) {
    Star sun;
    const double distance = glm::length(viewerPc);
    const glm::dvec3 dir = distance > 0.0 ? -viewerPc / distance : glm::dvec3(0.0, 0.0, 1.0);
    sun.raDeg = std::atan2(dir.y, dir.x) / kDegToRad;
    if (sun.raDeg < 0.0) {
        sun.raDeg += 360.0;
    }
    sun.decDeg = std::asin(std::clamp(dir.z, -1.0, 1.0)) / kDegToRad;
    sun.g = distance > 0.0 ? kSunAbsoluteG + 5.0 * std::log10(distance / 10.0) : -26.9;
    sun.bpRp = kSunBpRp;
    // Seen from `viewerPc` the Sun is at its own place, so its re-projected distance is `distance`.
    sun.parallaxMas = 0.0;
    sun.flags = kFlagNamed;
    return sun;
}

glm::dvec3 PositionPc(double raDeg, double decDeg, double distancePc) {
    return Direction(raDeg, decDeg) * distancePc;
}

double BvFromBpRp(double bpRp) {
    return -0.02 + 0.90 * bpRp - 0.07 * bpRp * bpRp;
}

bool ParseIndex(std::string_view json, Index& out, std::string& error) {
    out = {};
    Json::Value root;
    if (!Json::Parse(json, root, error)) {
        return false;
    }
    const auto fail = [&out, &error](std::string message) {
        out = {};
        error = std::move(message);
        return false;
    };
    if (root["format"].AsString("") != "ss-stars") {
        return fail("not a star index (\"format\" is not \"ss-stars\")");
    }
    out.version = static_cast<int>(root["version"].AsNumber(0.0));
    if (out.version != static_cast<int>(kFormatVersion)) {
        return fail("unsupported star index version " + std::to_string(out.version));
    }
    out.source = root["source"].AsString("");
    out.epoch = root["epoch"].AsString("");
    for (const Json::Value& row : root["layers"].Items()) {
        Layer layer;
        layer.layer = static_cast<int>(row["layer"].AsNumber(-1.0));
        layer.order = static_cast<int>(row["order"].AsNumber(-1.0));
        layer.gMin = static_cast<float>(row["gMin"].AsNumber(0.0));
        layer.gMax = static_cast<float>(row["gMax"].AsNumber(0.0));
        layer.count = static_cast<std::size_t>(row["count"].AsNumber(0.0));
        layer.preloaded = row["preloaded"].AsString("");
        if (layer.layer != static_cast<int>(out.layers.size()) || layer.order < 0 || layer.order > 8 ||
            !(layer.gMax > layer.gMin)) {
            return fail("layer " + std::to_string(out.layers.size()) + ": bad layer, order or magnitude range");
        }
        if (!out.layers.empty() && std::abs(out.layers.back().gMax - layer.gMin) > 1e-4f) {
            return fail("layer " + std::to_string(layer.layer) + " does not start where the previous one ends");
        }
        if (layer.preloaded.empty()) {
            const Json::Value& tiles = row["tiles"];
            if (static_cast<std::int64_t>(tiles.Size()) != HealPix::PixelCount(layer.order)) {
                return fail("layer " + std::to_string(layer.layer) + ": \"tiles\" must list every pixel");
            }
            std::size_t sum = 0;
            layer.tileSize.reserve(tiles.Size());
            for (const Json::Value& n : tiles.Items()) {
                const double v = n.AsNumber(-1.0);
                if (v < 0.0) {
                    return fail("layer " + std::to_string(layer.layer) + ": bad tile size");
                }
                layer.tileSize.push_back(static_cast<std::uint32_t>(v));
                sum += layer.tileSize.back();
            }
            if (sum != layer.count) {
                return fail("layer " + std::to_string(layer.layer) + ": tiles do not add up to \"count\"");
            }
        }
        out.layers.push_back(std::move(layer));
    }
    if (out.layers.empty()) {
        return fail("no layers");
    }
    return true;
}

std::string TilePath(int layer, std::int64_t pixel) {
    return "stars/L" + std::to_string(layer) + "/" + std::to_string(pixel) + ".bin";
}

std::string TileIdsPath(int layer, std::int64_t pixel) {
    return "stars/L" + std::to_string(layer) + "/" + std::to_string(pixel) + ".ids";
}

std::vector<int> LayersFor(const Index& index, float gLimit) {
    std::vector<int> layers;
    for (const Layer& layer : index.layers) {
        if (layer.gMin < gLimit) {
            layers.push_back(layer.layer);
        }
    }
    return layers;
}

bool ParseTile(const std::vector<std::uint8_t>& bytes, Tile& out, std::string& error) {
    out = {};
    if (bytes.size() < kTileHeaderBytes || std::memcmp(bytes.data(), kMagic, 4) != 0) {
        error = "not a star tile (bad magic)";
        return false;
    }
    if (ReadAt<std::uint32_t>(bytes, 4) != kFormatVersion) {
        error = "unsupported star tile version";
        return false;
    }
    const auto count = ReadAt<std::uint32_t>(bytes, 8);
    const auto pixel = ReadAt<std::int32_t>(bytes, 12);
    out.layer = ReadAt<std::uint8_t>(bytes, 16);
    out.order = ReadAt<std::uint8_t>(bytes, 17);
    out.gMin = ReadAt<float>(bytes, 20);
    out.gMax = ReadAt<float>(bytes, 24);
    out.pixel = pixel < 0 ? kAllSky : pixel;
    if (bytes.size() != kTileHeaderBytes + static_cast<std::size_t>(count) * kRecordBytes) {
        out = {};
        error = "star tile is " + std::to_string(bytes.size()) + " bytes, its header says " + std::to_string(count) +
                " stars";
        return false;
    }
    if (out.pixel != kAllSky && (out.order > HealPix::kMaxOrder || out.pixel >= HealPix::PixelCount(out.order))) {
        out = {};
        error = "star tile pixel out of range";
        return false;
    }
    out.stars.resize(count);
    if (count > 0) {
        std::memcpy(out.stars.data(), bytes.data() + kTileHeaderBytes, count * kRecordBytes);
    }
    return true;
}

std::vector<std::uint8_t> WriteTile(const Tile& tile) {
    std::vector<std::uint8_t> bytes(kTileHeaderBytes + tile.stars.size() * kRecordBytes, 0);
    std::memcpy(bytes.data(), kMagic, 4);
    WriteAt(bytes, 4, kFormatVersion);
    WriteAt(bytes, 8, static_cast<std::uint32_t>(tile.stars.size()));
    WriteAt(bytes, 12, static_cast<std::int32_t>(tile.pixel == kAllSky ? -1 : tile.pixel));
    WriteAt(bytes, 16, static_cast<std::uint8_t>(tile.layer));
    WriteAt(bytes, 17, static_cast<std::uint8_t>(tile.order));
    WriteAt(bytes, 20, tile.gMin);
    WriteAt(bytes, 24, tile.gMax);
    if (!tile.stars.empty()) {
        std::memcpy(bytes.data() + kTileHeaderBytes, tile.stars.data(), tile.stars.size() * kRecordBytes);
    }
    return bytes;
}

bool ParseIds(const std::vector<std::uint8_t>& bytes, std::size_t expected, std::vector<std::int64_t>& out,
              std::string& error) {
    out.clear();
    if (bytes.size() != expected * sizeof(std::int64_t)) {
        error = "star ids: " + std::to_string(bytes.size()) + " bytes for " + std::to_string(expected) + " stars";
        return false;
    }
    out.resize(expected);
    if (expected > 0) {
        std::memcpy(out.data(), bytes.data(), bytes.size());
    }
    return true;
}

} // namespace StarTiles
