// CPU check of the indoor-object read near walls (ShaderPatches::PatchIndoorBasis, wallMask + side): the patched tokens of a
// small fixture shader run on the CPU over a synthetic story, so no game shader, capture or device is needed.
// Read-only: console output only. Exit code 1 on a failure.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "features/shader_patches.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <array>
#include <functional>
#include <map>

namespace {
using V4 = std::array<float, 4>;
int g_checks = 0, g_failures = 0;
void Check(bool ok, const char* what) {
    g_checks++;
    if (!ok) g_failures++, std::printf("FAILED: %s\n", what);
}
enum : DWORD { kTemp = 0, kInput = 1, kConst = 2, kColorOut = 8, kSampler = 10 };
DWORD Reg(DWORD type, DWORD num) { return 0x80000000u | ((type & 7) << 28) | (((type >> 3) & 3) << 11) | num; }
DWORD D(DWORD type, DWORD num, DWORD mask = 0xF, bool sat = false) { return Reg(type, num) | (mask << 16) | (sat ? 0x00100000u : 0); }
DWORD S(DWORD type, DWORD num, DWORD swz = 0xE4) { return Reg(type, num) | (swz << 16); }

// The shape PatchIndoorBasis looks for: nrm of the normal, the room map read, the 4-light diffuse chain on c4..c7
std::vector<DWORD> Fixture() {
    std::vector<DWORD> t = {0xFFFF0300};
    const auto op = [&](DWORD o, std::vector<DWORD> a) { t.push_back(o | static_cast<DWORD>(a.size() << 24)); t.insert(t.end(), a.begin(), a.end()); };
    op(0x1F, {0x80010005, D(kInput, 0, 0x3)}); // dcl_texcoord1 v0.xy
    op(0x1F, {0x80020005, D(kInput, 1, 0x7)}); // dcl_texcoord2 v1.xyz (the world normal)
    op(0x1F, {0x90000000, D(kSampler, 0)});
    op(0x24, {D(kTemp, 0, 0x7), S(kInput, 1)});
    op(0x42, {D(kTemp, 1), S(kInput, 0), S(kSampler, 0)});
    for (DWORD k = 0; k < 4; k++) op(0x08, {D(kTemp, 3, 1u << k), S(kTemp, 0), S(kConst, k)});
    op(0x01, {D(kTemp, 2, 0xF, true), S(kTemp, 3)});
    op(0x05, {D(kTemp, 4, 0x7), S(kTemp, 2, 0x00), S(kConst, 4)});
    for (DWORD k = 1; k < 4; k++) op(0x04, {D(kTemp, 4, 0x7), S(kTemp, 2, 0x55 * k), S(kConst, 4 + k), S(kTemp, 4)});
    op(0x01, {D(kColorOut, 0), S(kTemp, 4)});
    t.push_back(0x0000FFFF);
    return t;
}

using Sampler = std::function<V4(float, float)>;
struct Cpu {
    std::map<DWORD, V4> c;
    std::map<DWORD, Sampler> s;
    bool known = true;
    V4 Run(const std::vector<DWORD>& t, const std::map<DWORD, V4>& in) {
        std::map<DWORD, V4> r, k = c;
        V4 out{};
        for (size_t i = 1; i < t.size() && t[i] != 0x0000FFFF;) {
            const DWORD o = t[i] & 0xFFFF, n = (t[i] >> 24) & 0xF;
            const DWORD* a = &t[i + 1];
            i += 1 + n;
            if (o == 0x1F) continue;
            if (o == 0x51) { V4 v; std::memcpy(v.data(), a + 1, 16); k[a[0] & 0x7FF] = v; continue; }
            const auto src = [&](DWORD x) {
                const DWORD type = ((x >> 28) & 7) | (((x >> 11) & 3) << 3), num = x & 0x7FF;
                const V4 v = type == kTemp ? r[num] : type == kInput ? in.at(num) : k[num];
                V4 q;
                for (int j = 0; j < 4; j++) q[j] = v[(x >> (16 + 2 * j)) & 3] * (((x >> 24) & 0xF) == 1 ? -1.0f : 1.0f);
                return q;
            };
            V4 x = src(a[1]), y{}, z{}, d{};
            if (o == 0x42) d = s.at(a[2] & 0x7FF)(x[0], x[1]);
            else {
                if (n > 2) y = src(a[2]);
                if (n > 3) z = src(a[3]);
                const float dot3 = x[0] * y[0] + x[1] * y[1] + x[2] * y[2], len = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
                for (int j = 0; j < 4; j++) switch (o) {
                    case 0x01: d[j] = x[j]; break;
                    case 0x02: d[j] = x[j] + y[j]; break;
                    case 0x04: d[j] = x[j] * y[j] + z[j]; break;
                    case 0x05: d[j] = x[j] * y[j]; break;
                    case 0x06: d[j] = 1.0f / x[0]; break;
                    case 0x08: d[j] = dot3; break;
                    case 0x0A: d[j] = std::min(x[j], y[j]); break;
                    case 0x0B: d[j] = std::max(x[j], y[j]); break;
                    case 0x13: d[j] = x[j] - std::floor(x[j]); break;
                    case 0x24: d[j] = x[j] / len; break;
                    case 0x58: d[j] = x[j] >= 0 ? y[j] : z[j]; break;
                    case 0x5A: d[j] = x[0] * y[0] + x[1] * y[1] + z[0]; break;
                    default: known = false;
                }
            }
            const DWORD type = ((a[0] >> 28) & 7) | (((a[0] >> 11) & 3) << 3);
            V4& w = type == kColorOut ? out : r[a[0] & 0x7FF];
            for (int j = 0; j < 4; j++)
                if (a[0] & (0x10000u << j)) w[j] = (a[0] & 0x00100000u) ? std::clamp(d[j], 0.0f, 1.0f) : d[j];
        }
        return out;
    }
};

// 64 x 64 tiles. The dark room is z < 20 for x < 30; everything else is one lit room, so its wall runs along z = 20 (seen
// from +z) and turns at x = 30: an outside corner. An open door is cut in the wall at tile x = 26. A door that counts as a wall
// (Doors block light) stands at x = 22 and 23: the mask holds its wall like any other.
// A wall stands free on the line x = 40, from z = 40 up, with a dimmer part of the same room on its -x side (x 34..39, z > 36).
bool Lit(int i, int j) { return !(j < 20 && i < 30) && !(i >= 34 && i < 40 && j > 36); }
V4 Map(int i, int j) { i = std::clamp(i, 0, 63), j = std::clamp(j, 0, 63); const float v = Lit(i, j) ? 0.5f : 0.05f; return {v, v, v, 1}; }
V4 Bilinear(float u, float v) {
    const float x = u * 64 - 0.5f, y = v * 64 - 0.5f, fx = x - std::floor(x), fy = y - std::floor(y);
    const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
    V4 o;
    for (int k = 0; k < 4; k++) o[k] = (Map(i, j)[k] * (1 - fx) + Map(i + 1, j)[k] * fx) * (1 - fy) + (Map(i, j + 1)[k] * (1 - fx) + Map(i + 1, j + 1)[k] * fx) * fy;
    return o;
}
V4 Walls(float u, float v) { // r -x, g +x, b -z, a +z; the door's wall is left out, as NoteWallMask does
    const int i = static_cast<int>(u * 64), j = static_cast<int>(v * 64);
    if (i > 32 && j > 32) return {i == 40 && j >= 40 ? 1.0f : 0.0f, i == 39 && j >= 40 ? 1.0f : 0.0f, 0, 0};
    const auto wall = [&](int a, int b) { return Lit(i, j) != Lit(a, b) && i != 26 ? 1.0f : 0.0f; };
    return {wall(i - 1, j), wall(i + 1, j), wall(i, j - 1), wall(i, j + 1)};
}
} // namespace

int main() {
    std::vector<DWORD> t = Fixture();
    ShaderPatches::IndoorBasisPatch p;
    Check(ShaderPatches::PatchIndoorBasis(t, 0, p, false, true, true), "the fixture is patched");
    Check(p.maskSampler >= 0 && p.sideConst >= 0 && p.ownTileConst == p.sideConst + 1, "the walls, side and own tile constants");
    if (g_failures) return 1;
    Cpu cpu;
    cpu.c[p.sizeConst] = {64, 64, 1 / 64.0f, 1 / 64.0f};
    cpu.c[p.strengthConst] = {1, 0, 0, 0};
    for (DWORD d = 0; d < 4; d++) cpu.s[p.firstSampler + d] = Bilinear;
    cpu.s[0] = Bilinear;
    cpu.s[static_cast<DWORD>(p.maskSampler)] = Walls;
    const DWORD own = static_cast<DWORD>(p.ownTileConst);
    // a pixel at (x, z) facing nz, of an object with the given own tile box (as OwnTile in lot_light_bridge.cpp makes it); past: the
    // sides (-x, +x, -z, +z) with nothing on them, which the box passes by 0.25; sides: walls given besides the mask's
    struct Own { int i = -1, j = 0; V4 past{}, sides{}; };
    const auto read = [&](float x, float z, float nz, const Own& o) {
        const bool on = o.i >= 0;
        cpu.c[own] = {o.i + 0.5f, o.j + 0.5f, 0, 0};
        cpu.c[own + 1] = on ? V4{o.i - 0.25f * o.past[0], o.j - 0.25f * o.past[2], o.i + 1 + 0.25f * o.past[1], o.j + 1 + 0.25f * o.past[3]} : V4{1, 1, -1, -1};
        cpu.c[own + 2] = o.sides, cpu.c[own + 3][3] = std::max(cpu.c[own + 3][3], 1.0f);
        return cpu.Run(t, {{0, {x / 64, z / 64, 0, 0}}, {1, {0, 0, nz, 0}}})[0];
    };
    const Own off, corner{29, 20, {1, 1, 0, 1}}, beside{25, 20, {1, 1, 0, 1}}, above{26, 20, {1, 1, 0, 1}, {0, 0, 1, 0}};
    const float in = 29.99f, past = 30.01f, face = 20.1f;
    std::printf("Outside corner, before: %.3f | %.3f past the wall's end\n", read(in, face, 1, off), read(past, face, 1, off));
    std::printf("Outside corner, own tile: %.3f | %.3f\n", read(in, face, 1, corner), read(past, face, 1, corner));
    Check(std::fabs(read(in, face, 1, off) - read(past, face, 1, off)) > 0.02f, "each pixel's own tile steps at the wall's end (the case under test)");
    Check(std::fabs(read(in, face, 1, corner) - read(past, face, 1, corner)) < 0.004f, "the object's own tile: no step past the wall's end");
    float worst = 0, inside = 0;
    for (float x = 29.02f; x < 30.18f; x += 0.01f) worst = std::max(worst, std::fabs(read(x, face, 1, corner) - read(x + 0.01f, face, 1, corner)));
    for (float x = 29.02f; x < 29.98f; x += 0.02f) inside = std::max(inside, std::fabs(read(x, face, 1, corner) - read(x, face, 1, off)));
    Check(worst < 0.01f, "smooth along the whole mitred piece");
    Check(inside < 1e-6f, "inside its own tile the read is as before");
    std::printf("Above a door, before: wall tile %.3f | door tile %.3f; with the side walled %.3f\n", read(25.99f, face, 1, beside), read(26.01f, face, 1, off), read(26.01f, face, 1, above));
    Check(std::fabs(read(25.99f, face, 1, beside) - read(26.01f, face, 1, off)) > 0.02f, "an opening's tile steps against the wall's (the case under test)");
    Check(std::fabs(read(25.99f, face, 1, beside) - read(26.01f, face, 1, above)) < 0.004f, "above the opening: the light of the wall beside it");
    // a door that counts as a wall, its origin in the lit room's tile 22, its other face 5 cm into the dark room: that face never takes
    // the lit room's tile, whatever the object's own tile is
    const Own door{22, 20, {1, 1, 0, 1}};
    float across = 0, step = 0;
    for (float x = 22.02f; x < 23.9f; x += 0.02f) {
        across = std::max(across, std::fabs(read(x, 19.95f, -1, door) - read(x, 19.95f, -1, off)));
        step = std::max(step, std::fabs(read(x, 19.95f, -1, door) - read(x + 0.02f, 19.95f, -1, door)));
    }
    std::printf("Closed door, the dark room's face: %.3f; lit room's face %.3f\n", read(22.5f, 19.95f, -1, door), read(22.5f, 20.05f, 1, door));
    Check(across < 1e-6f && step < 0.004f, "a face beyond the wall keeps its own room's light, with no step across the door");
    Check(read(22.5f, 19.95f, -1, door) < 0.1f && read(22.5f, 20.05f, 1, door) > 0.4f, "each face of a closed door shows its own room");
    float beyond = 0;
    for (float x = 20.0f; x < 28.7f; x += 0.05f) beyond = std::max(beyond, std::fabs(read(x, face, 1, corner) - read(x, face, 1, off)));
    Check(beyond < 1e-6f, "outside the box each pixel takes its own tile's walls");
    // the trim around that wall's end: its side pieces stop at z = 40, the end piece runs across from one face to the other
    const auto around = [&](float x, float z) { return read(x, z, -1, off); };
    const float lit = around(40.08f, 40.001f), dim = around(39.92f, 40.001f), before = std::fabs(around(40.08f, 39.999f) - lit);
    cpu.c[own + 3] = {64 / 0.075f, 0, -40 / 0.075f, 0}, cpu.c[own + 4] = {2e-4f, -2e-4f, 0, 0};
    const Own end{-1, 0, {}, {1 - 2e-4f, 1 - 2e-4f, 0, 0}};
    const auto cap = [&](float x, float z) { return read(x, z, -1, end); };
    std::printf("Wall end: sides %.3f | %.3f; the seam's step before %.3f, now %.4f and %.4f; middle %.3f\n", lit, dim, before, cap(40.08f, 39.999f) - lit, cap(39.92f, 39.999f) - dim, cap(40.001f, 39.9f));
    Check(before > 0.02f, "the end piece steps at the seam (the case under test)");
    Check(std::fabs(cap(40.08f, 39.999f) - lit) < 0.004f && std::fabs(cap(39.92f, 39.999f) - dim) < 0.004f, "a wall end piece meets both side pieces");
    float jump = 0;
    for (float x = 39.8f; x < 40.2f; x += 0.002f) jump = std::max(jump, std::fabs(cap(x, 39.9f) - cap(x + 0.002f, 39.9f)));
    Check(jump < 0.02f, "smooth across the wall end piece");
    cpu.c[own + 3] = {}, cpu.c[own + 4] = {};
    // the outside corner at (30, 20), with a room whose light changes from tile to tile: the two walls' trim meets on the diagonal
    for (DWORD d = 0; d < 4; d++)
        cpu.s[p.firstSampler + d] = [](float u, float v) {
            const auto at = [](int i, int j) { return Lit(i, j) ? 0.3f + 0.12f * static_cast<float>(i - 27) - 0.05f * static_cast<float>(j - 18) : 0.05f; };
            const float x = u * 64 - 0.5f, y = v * 64 - 0.5f, fx = x - std::floor(x), fy = y - std::floor(y);
            const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
            const float l = (at(i, j) * (1 - fx) + at(i + 1, j) * fx) * (1 - fy) + (at(i, j + 1) * (1 - fx) + at(i + 1, j + 1) * fx) * fy;
            return V4{l, l, l, 1};
        };
    const Own alongX{29, 20, {1, 1, 0, 1}}, alongZ{30, 19, {0, 1, 1, 1}};
    const float s = 0.575f;
    const auto pieceX = [&](float x, float z, bool turn) { // its wall at -z, the corner towards +x
        cpu.c[own + 3] = turn ? V4{64 / s, 0, -29.5f / s, 1 + 1e-4f} : V4{0, 0, 0, 1}, cpu.c[own + 4] = turn ? V4{2e-4f, 0, 0, 0} : V4{};
        Own o = alongX;
        if (turn) o.sides = {1 - 1e-4f, 0, 0, 0};
        return read(x, z, 1, o);
    };
    const auto pieceZ = [&](float x, float z, bool turn) { // its wall at -x, the corner towards +z
        cpu.c[own + 3] = turn ? V4{0, 64 / s, -19.5f / s, 1 + 1e-4f} : V4{0, 0, 0, 1}, cpu.c[own + 4] = turn ? V4{0, 0, 2e-4f, 0} : V4{};
        Own o = alongZ;
        if (turn) o.sides = {0, 0, 1 - 1e-4f, 0};
        return read(x, z, 1, o);
    };
    float seamBefore = 0, seam = 0, walk = 0, same = 0;
    for (float m = 0.076f; m < 0.19f; m += 0.01f) {
        seamBefore = std::max(seamBefore, std::fabs(pieceX(30 + m, 20 + m, false) - pieceZ(30 + m, 20 + m, false)));
        seam = std::max(seam, std::fabs(pieceX(30 + m, 20 + m, true) - pieceZ(30 + m, 20 + m, true)));
    }
    for (float x = 29.02f; x < 30.18f; x += 0.01f) walk = std::max(walk, std::fabs(pieceX(x, 20.1f, true) - pieceX(x + 0.01f, 20.1f, true)));
    for (float x = 29.02f; x < 29.45f; x += 0.02f) same = std::max(same, std::fabs(pieceX(x, 20.1f, true) - pieceX(x, 20.1f, false)));
    std::printf("Outside corner's mitre: step before %.3f, now %.5f; steepest along the piece %.4f per cm; first half changed by %.5f\n", seamBefore, seam, walk, same);
    Check(seamBefore > 0.02f, "the two walls' trim steps at the mitre (the case under test)");
    Check(seam < 0.002f, "the two walls' trim meets at the mitre");
    Check(walk < 0.012f, "smooth along the piece up to the corner");
    Check(same < 0.002f, "the half away from the corner reads as before");
    Check(cpu.known, "every instruction of the patched shader is known to this check");
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
