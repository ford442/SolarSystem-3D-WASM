#include "SmallBodyCatalog.h"

#include "../core/Json.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SmallBodies {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr float kPiF = 3.14159265358979f;
constexpr float kTwoPiF = 6.28318530717959f;
constexpr char kMagic[4] = {'S', 'S', 'S', 'B'};
constexpr int kHEdgeCount = 17;

struct FamilyRow {
    Family family;
    const char* id;
    const char* name;
};
constexpr FamilyRow kFamilies[kFamilyCount] = {
    {Family::MainBelt, "mba", "Main belt"},
    {Family::NearEarth, "neo", "Near-Earth object"},
    {Family::Trojan, "trojan", "Jupiter trojan"},
    {Family::Centaur, "centaur", "Centaur"},
    {Family::TransNeptunian, "tno", "Trans-Neptunian object"},
    {Family::Comet, "comet", "Comet"},
};

std::size_t RecordOffset(std::size_t epochCount) {
    const std::size_t end = kChunkHeaderBytes + 8 * epochCount;
    return (end + 15) & ~static_cast<std::size_t>(15);
}

double WrapTwoPi(double angle) {
    double wrapped = std::fmod(angle, kTwoPi);
    if (wrapped < 0.0) {
        wrapped += kTwoPi;
    }
    return wrapped;
}

std::uint16_t QuantiseAngle(double angle, double range) {
    const double v = std::round(angle / range * 65535.0);
    if (range >= kTwoPi - 1e-12) {
        // A full turn: 65535 is 2π, which is 0.
        const long wrapped = static_cast<long>(v) % 65535;
        return static_cast<std::uint16_t>(wrapped < 0 ? wrapped + 65535 : wrapped);
    }
    return static_cast<std::uint16_t>(std::clamp(v, 0.0, 65535.0));
}

bool ValidFileName(const std::string& name) {
    return !name.empty() && name.find("..") == std::string::npos && name.front() != '/' &&
           name.find('\\') == std::string::npos;
}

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

const char* FamilyId(Family family) {
    const int i = static_cast<int>(family);
    return i >= 0 && i < kFamilyCount ? kFamilies[i].id : "unknown";
}

const char* FamilyName(Family family) {
    const int i = static_cast<int>(family);
    return i >= 0 && i < kFamilyCount ? kFamilies[i].name : "Unknown";
}

bool FamilyFromId(std::string_view id, Family& out) {
    for (const FamilyRow& row : kFamilies) {
        if (id == row.id) {
            out = row.family;
            return true;
        }
    }
    return false;
}

Elements Decode(const Record& record) {
    Elements el;
    el.aAu = record.a;
    el.e = record.e;
    el.meanAnomalyRad = record.meanAnomaly;
    el.meanMotionRadPerDay = record.meanMotion;
    el.iRad = record.incl / 65535.0 * kPi;
    el.nodeRad = record.node / 65535.0 * kTwoPi;
    el.periRad = record.peri / 65535.0 * kTwoPi;
    el.h = record.absMag / 500.0;
    el.comet = (record.flags & kFlagComet) != 0;
    el.slope = el.comet ? record.slope / 10.0 : record.slope / 100.0 - 0.5;
    return el;
}

Record Encode(const Elements& el, std::uint32_t number, std::uint8_t flags) {
    Record r;
    r.a = static_cast<float>(el.aAu);
    r.e = static_cast<float>(el.e);
    r.meanAnomaly = static_cast<float>(WrapTwoPi(el.meanAnomalyRad));
    if (r.meanAnomaly >= kTwoPiF) {
        r.meanAnomaly = 0.0f;
    }
    r.meanMotion = static_cast<float>(el.meanMotionRadPerDay);
    r.incl = QuantiseAngle(std::clamp(el.iRad, 0.0, kPi), kPi);
    r.node = QuantiseAngle(WrapTwoPi(el.nodeRad), kTwoPi);
    r.peri = QuantiseAngle(WrapTwoPi(el.periRad), kTwoPi);
    r.absMag = static_cast<std::int16_t>(std::clamp(std::round(el.h * 500.0), -32768.0, 32767.0));
    r.number = number;
    const bool comet = el.comet || (flags & kFlagComet) != 0;
    r.flags = static_cast<std::uint8_t>(flags | (comet ? kFlagComet : 0));
    const double slope = comet ? el.slope * 10.0 : (el.slope + 0.5) * 100.0;
    r.slope = static_cast<std::uint8_t>(std::clamp(std::round(slope), 0.0, 255.0));
    return r;
}

double SolveKepler(double m, double e) {
    e = std::clamp(e, 0.0, 0.999999);
    m = WrapTwoPi(m + kPi) - kPi; // [-π, π)
    // Danby's starting value: Newton then converges for every e < 1.
    double eAnom = m + 0.85 * e * (m < 0.0 ? -1.0 : 1.0);
    for (int k = 0; k < 50; ++k) {
        const double f = eAnom - e * std::sin(eAnom) - m;
        const double step = f / (1.0 - e * std::cos(eAnom));
        eAnom -= step;
        if (std::abs(step) < 1e-14) {
            break;
        }
    }
    return eAnom;
}

glm::dvec3 PositionAu(const Elements& el, double dtDays) {
    const double e = std::clamp(el.e, 0.0, 0.999999);
    const double m = el.meanAnomalyRad + el.meanMotionRadPerDay * dtDays;
    const double eAnom = SolveKepler(m, e);
    const double xp = el.aAu * (std::cos(eAnom) - e);
    const double yp = el.aAu * std::sqrt(1.0 - e * e) * std::sin(eAnom);
    const double cw = std::cos(el.periRad), sw = std::sin(el.periRad);
    const double cn = std::cos(el.nodeRad), sn = std::sin(el.nodeRad);
    const double ci = std::cos(el.iRad), si = std::sin(el.iRad);
    const glm::dvec3 p(cw * cn - sw * sn * ci, cw * sn + sw * cn * ci, sw * si);
    const glm::dvec3 q(-sw * cn - cw * sn * ci, -sw * sn + cw * cn * ci, cw * si);
    return xp * p + yp * q;
}

glm::vec3 ShaderPositionAu(const Record& record, float dtDays) {
    // smallBodies.vs, line for line (float, the same iteration count and start).
    const float e = std::clamp(record.e, 0.0f, 0.999f);
    float m = record.meanAnomaly + record.meanMotion * dtDays;
    m = m - kTwoPiF * std::floor((m + kPiF) / kTwoPiF); // [-π, π)
    float eAnom = m + 0.85f * e * (m < 0.0f ? -1.0f : 1.0f);
    for (int k = 0; k < 8; ++k) {
        eAnom -= (eAnom - e * std::sin(eAnom) - m) / (1.0f - e * std::cos(eAnom));
    }
    const float i = static_cast<float>(record.incl) / 65535.0f * kPiF;
    const float node = static_cast<float>(record.node) / 65535.0f * kTwoPiF;
    const float peri = static_cast<float>(record.peri) / 65535.0f * kTwoPiF;
    const float xp = record.a * (std::cos(eAnom) - e);
    const float yp = record.a * std::sqrt(1.0f - e * e) * std::sin(eAnom);
    const float cw = std::cos(peri), sw = std::sin(peri);
    const float cn = std::cos(node), sn = std::sin(node);
    const float ci = std::cos(i), si = std::sin(i);
    const glm::vec3 p(cw * cn - sw * sn * ci, cw * sn + sw * cn * ci, sw * si);
    const glm::vec3 q(-sw * cn - cw * sn * ci, -sw * sn + cw * cn * ci, cw * si);
    return xp * p + yp * q;
}

double ApparentMagnitude(const Elements& el, const glm::dvec3& bodyAu, const glm::dvec3& observerAu) {
    const double r = std::max(glm::length(bodyAu), 1e-6);
    const glm::dvec3 toBody = bodyAu - observerAu;
    const double delta = std::max(glm::length(toBody), 1e-9);
    if (el.comet) {
        return el.h + 5.0 * std::log10(delta) + el.slope * std::log10(r);
    }
    const double cosAlpha = std::clamp(glm::dot(bodyAu, toBody) / (r * delta), -1.0, 1.0);
    const double tanHalf = std::tan(0.5 * std::acos(cosAlpha));
    const double phi1 = std::exp(-3.33 * std::pow(tanHalf, 0.63));
    const double phi2 = std::exp(-1.87 * std::pow(tanHalf, 1.22));
    const double g = el.slope;
    const double phase = std::max((1.0 - g) * phi1 + g * phi2, 1e-12);
    return el.h + 5.0 * std::log10(r * delta) - 2.5 * std::log10(phase);
}

double DiameterKmFromH(double h, double albedo) {
    return 1329.0 / std::sqrt(std::max(albedo, 1e-3)) * std::pow(10.0, -h / 5.0);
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
    if (root["format"].AsString("") != "ss-smallbodies") {
        return fail("not a small-body index (\"format\" is not \"ss-smallbodies\")");
    }
    out.version = static_cast<int>(root["version"].AsNumber(0.0));
    if (out.version != static_cast<int>(kFormatVersion)) {
        return fail("unsupported small-body index version " + std::to_string(out.version));
    }
    out.source = root["source"].AsString("");
    out.generated = root["generated"].AsString("");
    out.closeApproaches = root["closeApproaches"].AsString("");
    if (!out.closeApproaches.empty() && !ValidFileName(out.closeApproaches)) {
        return fail("bad \"closeApproaches\" file name");
    }
    const Json::Value& chunks = root["chunks"];
    if (!chunks.IsArray() || chunks.Size() == 0) {
        return fail("missing \"chunks\"");
    }
    std::map<std::pair<int, int>, std::uint32_t> parts;
    for (const Json::Value& row : chunks.Items()) {
        ChunkInfo chunk;
        chunk.file = row["file"].AsString("");
        chunk.names = row["names"].AsString("");
        if (!ValidFileName(chunk.file) || (!chunk.names.empty() && !ValidFileName(chunk.names))) {
            return fail("bad chunk file name");
        }
        if (!FamilyFromId(row["family"].AsString(""), chunk.family)) {
            return fail(chunk.file + ": unknown family \"" + row["family"].AsString("") + "\"");
        }
        chunk.part = static_cast<int>(row["part"].AsNumber(-1.0));
        const double count = row["count"].AsNumber(0.0);
        if (chunk.part < 0 || !(count >= 1.0) || count > 16777216.0) {
            return fail(chunk.file + ": bad \"part\" or \"count\"");
        }
        chunk.count = static_cast<std::uint32_t>(count);
        for (const Json::Value& epoch : row["epochs"].Items()) {
            if (!epoch.IsNumber()) {
                return fail(chunk.file + ": bad epoch");
            }
            chunk.epochsJd.push_back(epoch.AsNumber());
        }
        if (chunk.epochsJd.empty() || chunk.epochsJd.size() > 65535 ||
            !std::is_sorted(chunk.epochsJd.begin(), chunk.epochsJd.end())) {
            return fail(chunk.file + ": \"epochs\" must be a non-empty ascending list");
        }
        chunk.validFromJd = row["validFrom"].AsNumber(-1e300);
        chunk.validToJd = row["validTo"].AsNumber(1e300);
        if (!(chunk.validFromJd < chunk.validToJd)) {
            return fail(chunk.file + ": empty validity range");
        }
        chunk.hMin = static_cast<float>(row["hMin"].AsNumber(0.0));
        chunk.hMax = static_cast<float>(row["hMax"].AsNumber(0.0));
        for (const Json::Value& edge : row["hEdges"].Items()) {
            chunk.hEdges.push_back(static_cast<float>(edge.AsNumber(0.0)));
        }
        if (chunk.hEdges.size() != kHEdgeCount || !std::is_sorted(chunk.hEdges.begin(), chunk.hEdges.end())) {
            return fail(chunk.file + ": \"hEdges\" must be 17 ascending values");
        }
        chunk.bytes = static_cast<std::size_t>(row["bytes"].AsNumber(0.0));
        const std::size_t expected = RecordOffset(chunk.epochsJd.size()) +
                                     static_cast<std::size_t>(chunk.count) * chunk.epochsJd.size() * kRecordBytes;
        if (chunk.bytes != expected) {
            return fail(chunk.file + ": \"bytes\" does not match count × epochs");
        }
        const auto key = std::make_pair(static_cast<int>(chunk.family), chunk.part);
        const auto found = parts.find(key);
        if (found != parts.end() && found->second != chunk.count) {
            return fail(chunk.file + ": slices of one part disagree on \"count\"");
        }
        parts[key] = chunk.count;
        out.chunks.push_back(std::move(chunk));
    }
    for (const auto& [key, count] : parts) {
        out.objects += count;
    }
    return true;
}

Record Chunk::At(std::size_t block, std::size_t i) const {
    Record record;
    std::memcpy(&record, bytes.data() + recordOffset + (block * count + i) * kRecordBytes, kRecordBytes);
    return record;
}

bool ParseChunk(std::vector<std::uint8_t> bytes, Chunk& out, std::string& error) {
    out = {};
    if (bytes.size() < kChunkHeaderBytes || std::memcmp(bytes.data(), kMagic, 4) != 0) {
        error = "not a small-body chunk (bad magic)";
        return false;
    }
    const auto version = ReadAt<std::uint32_t>(bytes, 4);
    if (version != kFormatVersion) {
        error = "unsupported chunk version " + std::to_string(version);
        return false;
    }
    const auto count = ReadAt<std::uint32_t>(bytes, 8);
    const auto epochs = ReadAt<std::uint16_t>(bytes, 12);
    const auto family = ReadAt<std::uint8_t>(bytes, 14);
    if (count == 0 || epochs == 0 || family >= kFamilyCount) {
        error = "bad chunk header";
        return false;
    }
    const std::size_t offset = RecordOffset(epochs);
    const std::size_t expected = offset + static_cast<std::size_t>(count) * epochs * kRecordBytes;
    if (bytes.size() != expected) {
        error = "chunk is " + std::to_string(bytes.size()) + " bytes, its header says " + std::to_string(expected);
        return false;
    }
    out.epochsJd.resize(epochs);
    for (std::size_t k = 0; k < epochs; ++k) {
        out.epochsJd[k] = ReadAt<double>(bytes, kChunkHeaderBytes + 8 * k);
    }
    if (!std::is_sorted(out.epochsJd.begin(), out.epochsJd.end())) {
        out = {};
        error = "chunk epochs are not ascending";
        return false;
    }
    out.family = static_cast<Family>(family);
    out.count = count;
    out.recordOffset = offset;
    out.bytes = std::move(bytes);
    return true;
}

std::vector<std::uint8_t> WriteChunk(Family family, const std::vector<double>& epochsJd,
                                     const std::vector<Record>& records) {
    const std::size_t epochs = epochsJd.size();
    const std::size_t count = epochs ? records.size() / epochs : 0;
    const std::size_t offset = RecordOffset(epochs);
    std::vector<std::uint8_t> bytes(offset + count * epochs * kRecordBytes, 0);
    std::memcpy(bytes.data(), kMagic, 4);
    WriteAt(bytes, 4, kFormatVersion);
    WriteAt(bytes, 8, static_cast<std::uint32_t>(count));
    WriteAt(bytes, 12, static_cast<std::uint16_t>(epochs));
    WriteAt(bytes, 14, static_cast<std::uint8_t>(family));
    for (std::size_t k = 0; k < epochs; ++k) {
        WriteAt(bytes, kChunkHeaderBytes + 8 * k, epochsJd[k]);
    }
    if (count * epochs > 0) {
        std::memcpy(bytes.data() + offset, records.data(), count * epochs * kRecordBytes);
    }
    return bytes;
}

std::size_t BlockFor(const std::vector<double>& epochsJd, double jd) {
    if (epochsJd.size() < 2) {
        return 0;
    }
    const auto upper = std::lower_bound(epochsJd.begin(), epochsJd.end(), jd);
    if (upper == epochsJd.begin()) {
        return 0;
    }
    if (upper == epochsJd.end()) {
        return epochsJd.size() - 1;
    }
    const std::size_t hi = static_cast<std::size_t>(upper - epochsJd.begin());
    return (jd - epochsJd[hi - 1] <= *upper - jd) ? hi - 1 : hi;
}

double CountBelow(const ChunkInfo& chunk, float h) {
    if (chunk.hEdges.size() != kHEdgeCount || chunk.count == 0) {
        return 0.0;
    }
    const double last = static_cast<double>(chunk.count - 1);
    if (h <= chunk.hEdges.front()) {
        return 0.0;
    }
    if (h > chunk.hEdges.back()) {
        return static_cast<double>(chunk.count);
    }
    for (int k = 0; k + 1 < kHEdgeCount; ++k) {
        const float lo = chunk.hEdges[static_cast<std::size_t>(k)];
        const float hi = chunk.hEdges[static_cast<std::size_t>(k + 1)];
        if (h > hi) {
            continue;
        }
        const double t = hi > lo ? (h - lo) / static_cast<double>(hi - lo) : 1.0;
        const double p0 = std::floor(k * last / 16.0);
        const double p1 = std::floor((k + 1) * last / 16.0);
        return std::min(p0 + t * (p1 - p0) + 1.0, static_cast<double>(chunk.count));
    }
    return static_cast<double>(chunk.count);
}

Plan PlanBudget(const Index& index, std::size_t budget, double jd, bool includeMainBelt) {
    Plan plan;
    // One slice per part: the one serving `jd`, else the one whose range is nearest.
    std::map<std::pair<int, int>, std::size_t> chosen;
    // 0 inside [validFrom, validTo); outside, how far (and never 0, so a date on a boundary
    // goes to the slice that starts there).
    const auto distance = [jd](const ChunkInfo& c) {
        if (jd < c.validFromJd) {
            return c.validFromJd - jd + 1e-9;
        }
        return jd >= c.validToJd ? jd - c.validToJd + 1e-9 : 0.0;
    };
    for (std::size_t i = 0; i < index.chunks.size(); ++i) {
        const ChunkInfo& chunk = index.chunks[i];
        if (!includeMainBelt && chunk.family == Family::MainBelt) {
            continue;
        }
        const auto key = std::make_pair(static_cast<int>(chunk.family), chunk.part);
        const auto found = chosen.find(key);
        if (found == chosen.end() || distance(chunk) < distance(index.chunks[found->second])) {
            chosen[key] = i;
        }
    }
    if (chosen.empty() || budget == 0) {
        return plan;
    }
    float lo = 1e9f;
    float hi = -1e9f;
    double everything = 0.0;
    for (const auto& [key, i] : chosen) {
        lo = std::min(lo, index.chunks[i].hMin);
        hi = std::max(hi, index.chunks[i].hMax);
        everything += index.chunks[i].count;
    }
    const auto total = [&](float h) {
        double sum = 0.0;
        for (const auto& [key, i] : chosen) {
            sum += std::floor(CountBelow(index.chunks[i], h));
        }
        return sum;
    };
    float cutoff = hi + 1.0f;
    if (everything > static_cast<double>(budget)) {
        float a = lo;
        float b = hi + 1.0f;
        for (int k = 0; k < 48; ++k) {
            const float mid = 0.5f * (a + b);
            if (total(mid) <= static_cast<double>(budget)) {
                a = mid;
            } else {
                b = mid;
            }
        }
        cutoff = a;
    }
    plan.hCutoff = cutoff;
    for (const auto& [key, i] : chosen) {
        const auto draw = static_cast<std::uint32_t>(std::floor(CountBelow(index.chunks[i], cutoff)));
        if (draw > 0) {
            plan.items.push_back({i, std::min(draw, index.chunks[i].count)});
            plan.total += plan.items.back().drawCount;
        }
    }
    // Brightest parts first: the streamer fetches in this order.
    std::sort(plan.items.begin(), plan.items.end(), [&index](const Plan::Item& x, const Plan::Item& y) {
        return index.chunks[x.chunk].hMin < index.chunks[y.chunk].hMin;
    });
    return plan;
}

bool ParseCloseApproaches(std::string_view json, std::vector<CloseApproach>& out, std::string& error) {
    out.clear();
    Json::Value root;
    if (!Json::Parse(json, root, error)) {
        return false;
    }
    const Json::Value& fields = root["fields"];
    const char* const kWant[] = {"des", "jd", "distAu", "vRelKmS", "h"};
    if (fields.Size() != 5) {
        error = "close approaches: want fields des, jd, distAu, vRelKmS, h";
        return false;
    }
    for (std::size_t k = 0; k < 5; ++k) {
        if (fields[k].AsString("") != kWant[k]) {
            error = "close approaches: want fields des, jd, distAu, vRelKmS, h";
            return false;
        }
    }
    for (const Json::Value& row : root["data"].Items()) {
        CloseApproach approach;
        approach.designation = row[0].AsString("");
        approach.julianDate = row[1].AsNumber(0.0);
        approach.distanceAu = row[2].AsNumber(-1.0);
        approach.velocityKmS = row[3].AsNumber(0.0);
        approach.h = row[4].AsNumber(99.0);
        if (approach.designation.empty() || approach.julianDate <= 0.0 || approach.distanceAu < 0.0) {
            out.clear();
            error = "close approaches: bad row";
            return false;
        }
        out.push_back(std::move(approach));
    }
    if (!std::is_sorted(out.begin(), out.end(),
                        [](const CloseApproach& x, const CloseApproach& y) { return x.julianDate < y.julianDate; })) {
        out.clear();
        error = "close approaches are not sorted by date";
        return false;
    }
    return true;
}

const CloseApproach* NextApproach(const std::vector<CloseApproach>& list, double jd) {
    const auto it = std::upper_bound(list.begin(), list.end(), jd,
                                     [](double value, const CloseApproach& a) { return value < a.julianDate; });
    return it == list.end() ? nullptr : &*it;
}

const CloseApproach* NextApproachOf(const std::vector<CloseApproach>& list, std::string_view designation, double jd) {
    for (auto it = std::upper_bound(list.begin(), list.end(), jd,
                                    [](double value, const CloseApproach& a) { return value < a.julianDate; });
         it != list.end(); ++it) {
        if (it->designation == designation) {
            return &*it;
        }
    }
    return nullptr;
}

std::string CadDesignation(std::string_view name) {
    while (!name.empty() && name.front() == ' ') {
        name.remove_prefix(1);
    }
    while (!name.empty() && name.back() == ' ') {
        name.remove_suffix(1);
    }
    if (!name.empty() && name.front() == '(') {
        const std::size_t close = name.find(')');
        if (close != std::string_view::npos) {
            return std::string(name.substr(1, close - 1));
        }
    }
    // A comet "C/1995 O1 (Hale-Bopp)" or "1P/Halley": the designation before the name.
    const std::size_t paren = name.find(" (");
    if (paren != std::string_view::npos) {
        name = name.substr(0, paren);
    }
    return std::string(name);
}

} // namespace SmallBodies
