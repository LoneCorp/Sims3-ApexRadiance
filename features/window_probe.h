#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Window probe (a temporary diagnostic of Sun Rays; it changes nothing that is drawn): the game's window and glass door
// draws, to see whether each window's own mesh (its frame and bars) can be read at the draw and turned into a pane mask.
// A draw is taken to be a window when its pixel shader and vertex shader have the ids a window mod found for them on Steam
// 1.67.2 (FNV-1a over the shader's tokens up to the end token): unverified here, so the log lists what was seen. For the
// first draws it logs the mesh's size, the object matrix and a character picture of the mesh seen from the front.
#include "apex_log.h"
#include "d3d9_hooks.h"
#include "rig_tracker.h"
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>
#include <unordered_map>
#include <vector>

namespace WindowProbe {

constexpr uint32_t kWindowPs = 0x638E868Au, kWindowVs = 0xC3F2EB1Cu, kDoorVs = 0x19C6F0B4u;
constexpr int kMaxDraws = 400;   // draws logged in a session
constexpr ULONGLONG kQuietMs = 60000; // nothing is taken while the lot loads: the first minute is skipped
constexpr float kTakeRadius = 0.35f; // a window's own draw lies on its pane; curtains and furniture lie further off
constexpr int kMaxPictures = 16; // large meshes only (a window model with its bars as geometry) // different meshes drawn as a picture
constexpr int kPicW = 24, kPicH = 32;
constexpr int kBigW = 96, kBigH = 48; // the grid of a window texture sheet

struct State {
    std::unordered_map<const void*, uint32_t> psHash, vsHash;
    uint32_t curPs = 0, curVs = 0;
    std::vector<uint64_t> seen;
    int logged = 0, pictures = 0;
    bool announced = false;
    int rigDraws = 0, summaries = 0, texPics = 0;
    ULONGLONG startTick = 0;
    std::vector<uintptr_t> texSeen; // textures already drawn as a picture
    float nearest = 1e30f; // the closest a rig-lit draw has come to a pane (horizontal), seen in this session
    std::vector<float> panes; // the centre (x y z) of each glass pane, in lot coordinates, three floats each
};
inline State g;

// The panes the lot has (centres in lot coordinates): the draws whose object lies at one of them are the ones logged.
inline void SetPanes(const float* centres, int n) { g.panes.assign(centres, centres + static_cast<size_t>(n) * 3); }

// The object's centre in lot coordinates: rig+0x140 of the light rig the game bound for the object being drawn (docs/engine/light-objects-and-rigs.md)
inline bool RigCentre(uintptr_t rig, float c[3]) {
    __try {
        const float* p = reinterpret_cast<const float*>(rig + 0x140);
        c[0] = p[0], c[1] = p[1], c[2] = p[2];
        return std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline uint32_t HashTokens(const std::vector<DWORD>& t) {
    uint32_t h = 2166136261u;
    for (const DWORD v : t) {
        for (int k = 0; k < 4; k++) {
            h ^= (v >> (k * 8)) & 255u;
            h *= 16777619u;
        }
        if (v == 0x0000FFFFu) break;
    }
    return h;
}

template <class Shader> uint32_t IdOf(Shader* s) {
    UINT size = 0;
    if (FAILED(s->GetFunction(nullptr, &size)) || size < 8 || size > (1u << 20)) return 0;
    std::vector<DWORD> tokens((size + 3) / 4, 0);
    UINT got = size;
    if (FAILED(s->GetFunction(tokens.data(), &got))) return 0;
    return HashTokens(tokens);
}

inline D3D9Hooks::HookAction OnSetPs(D3D9Hooks::DeviceContext&, IDirect3DPixelShader9* s) {
    if (g.logged >= kMaxDraws) return D3D9Hooks::HookAction::Continue;
    if (!s) {
        g.curPs = 0;
        return D3D9Hooks::HookAction::Continue;
    }
    auto it = g.psHash.find(s);
    if (it == g.psHash.end()) {
        if (g.psHash.size() > 8192) g.psHash.clear(); // (an address a shader left may be reused)
        it = g.psHash.emplace(s, IdOf(s)).first;
        if (it->second == kWindowPs) LOG_INFO("[WindowProbe] the window pixel shader id was seen (unverified id)");
    }
    g.curPs = it->second;
    return D3D9Hooks::HookAction::Continue;
}

inline D3D9Hooks::HookAction OnSetVs(D3D9Hooks::DeviceContext&, IDirect3DVertexShader9* s) {
    if (g.logged >= kMaxDraws) return D3D9Hooks::HookAction::Continue;
    if (!s) {
        g.curVs = 0;
        return D3D9Hooks::HookAction::Continue;
    }
    auto it = g.vsHash.find(s);
    if (it == g.vsHash.end()) {
        if (g.vsHash.size() > 8192) g.vsHash.clear();
        it = g.vsHash.emplace(s, IdOf(s)).first;
        if (it->second == kWindowVs || it->second == kDoorVs) LOG_INFO(std::format("[WindowProbe] a window or door vertex shader id was seen ({:08x}, unverified ids)", it->second));
    }
    g.curVs = it->second;
    return D3D9Hooks::HookAction::Continue;
}

// The mesh seen from the front as characters: '#' covered, '.' open; the vertical axis is the object's y
inline void Picture(const std::vector<float>& px, const std::vector<float>& py, const std::vector<uint32_t>& idx, const float lo[2], const float hi[2], const std::string& tag) {
    std::vector<char> grid(static_cast<size_t>(kPicW) * kPicH, '.');
    const float sx = hi[0] - lo[0] + 1e-6f, sy = hi[1] - lo[1] + 1e-6f;
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        const float x0 = (px[idx[t]] - lo[0]) / sx * kPicW, y0 = (py[idx[t]] - lo[1]) / sy * kPicH;
        const float x1 = (px[idx[t + 1]] - lo[0]) / sx * kPicW, y1 = (py[idx[t + 1]] - lo[1]) / sy * kPicH;
        const float x2 = (px[idx[t + 2]] - lo[0]) / sx * kPicW, y2 = (py[idx[t + 2]] - lo[1]) / sy * kPicH;
        const float det = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
        if (std::fabs(det) < 1e-6f) continue;
        const int cx0 = std::max(0, static_cast<int>(std::min({x0, x1, x2}))), cx1 = std::min(kPicW - 1, static_cast<int>(std::max({x0, x1, x2})));
        const int cy0 = std::max(0, static_cast<int>(std::min({y0, y1, y2}))), cy1 = std::min(kPicH - 1, static_cast<int>(std::max({y0, y1, y2})));
        for (int cy = cy0; cy <= cy1; cy++)
            for (int cx = cx0; cx <= cx1; cx++) {
                const float qx = cx + 0.5f, qy = cy + 0.5f;
                const float e0 = ((x1 - x0) * (qy - y0) - (y1 - y0) * (qx - x0)) / det;
                const float e1 = ((x2 - x1) * (qy - y1) - (y2 - y1) * (qx - x1)) / det;
                const float e2 = ((x0 - x2) * (qy - y2) - (y0 - y2) * (qx - x2)) / det;
                if (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f) grid[static_cast<size_t>(cy) * kPicW + cx] = '#';
            }
    }
    for (int row = kPicH - 1; row >= 0; row--) // (the top of the window first)
        LOG_INFO(std::format("[WindowProbe] {} |{}|", tag, std::string(&grid[static_cast<size_t>(row) * kPicW], kPicW)));
}


// ---- the textures bound for a window draw: where is the frame, as a picture of the texture's alpha (a window's bars may live in a texture) ----
inline int AlphaAt(D3DFORMAT f, const unsigned char* base, int pitch, int w, int h, int px, int py) {
    px = std::clamp(px, 0, w - 1);
    py = std::clamp(py, 0, h - 1);
    const unsigned fmt = static_cast<unsigned>(f);
    if (fmt == 0x31545844u || fmt == 0x33545844u || fmt == 0x35545844u) { // DXT1, DXT3, DXT5
        const int bs = fmt == 0x31545844u ? 8 : 16;
        const unsigned char* b = base + (py / 4) * pitch + (px / 4) * bs;
        const int ix = px & 3, iy = py & 3;
        if (fmt == 0x31545844u) {
            const int c0 = b[0] | (b[1] << 8), c1 = b[2] | (b[3] << 8);
            const int idx = (b[4 + iy] >> (2 * ix)) & 3;
            return (c0 <= c1 && idx == 3) ? 0 : 255;
        }
        if (fmt == 0x33545844u) {
            const int nib = (b[iy * 2 + (ix >> 1)] >> ((ix & 1) * 4)) & 15;
            return nib * 17;
        }
        const int a0 = b[0], a1 = b[1];
        unsigned long long bits = 0;
        for (int k = 0; k < 6; k++) bits |= static_cast<unsigned long long>(b[2 + k]) << (8 * k);
        const int idx = static_cast<int>((bits >> (3 * (iy * 4 + ix))) & 7);
        if (idx == 0) return a0;
        if (idx == 1) return a1;
        if (a0 > a1) return ((8 - idx) * a0 + (idx - 1) * a1) / 7;
        if (idx == 6) return 0;
        if (idx == 7) return 255;
        return ((6 - idx) * a0 + (idx - 1) * a1) / 5;
    }
    if (f == D3DFMT_A8R8G8B8) return base[py * pitch + px * 4 + 3];
    if (f == D3DFMT_A8) return base[py * pitch + px];
    return 255;
}

inline void TexturePictures(IDirect3DDevice9* dev, const std::string& tag) {
    for (DWORD stage = 0; stage < 4; stage++) {
        IDirect3DBaseTexture9* bt = nullptr;
        if (FAILED(dev->GetTexture(stage, &bt)) || !bt) continue;
        if (bt->GetType() == D3DRTYPE_TEXTURE) {
            auto* t = static_cast<IDirect3DTexture9*>(bt);
            D3DSURFACE_DESC d{};
            if (SUCCEEDED(t->GetLevelDesc(0, &d))) {
                const unsigned fmt = static_cast<unsigned>(d.Format);
                const char* cc = fmt == 0x31545844u ? "DXT1" : fmt == 0x33545844u ? "DXT3" : fmt == 0x35545844u ? "DXT5" : d.Format == D3DFMT_A8R8G8B8 ? "A8R8G8B8" : d.Format == D3DFMT_X8R8G8B8 ? "X8R8G8B8" : "other";
                LOG_INFO(std::format("[WindowProbe] {} texture stage {}: {}x{} format {} ({}) pool {} usage {:#x}", tag, stage, d.Width, d.Height, cc, fmt, static_cast<int>(d.Pool), static_cast<unsigned>(d.Usage)));
                D3DLOCKED_RECT lr{};
                if (d.Pool != D3DPOOL_DEFAULT && SUCCEEDED(t->LockRect(0, &lr, nullptr, D3DLOCK_READONLY)) && lr.pBits) {
                    int lo = 255, hi = 0;
                    std::string rows[kPicH];
                    for (int gy = 0; gy < kPicH; gy++) {
                        for (int gx = 0; gx < kPicW; gx++) {
                            const int a = AlphaAt(d.Format, static_cast<const unsigned char*>(lr.pBits), lr.Pitch, static_cast<int>(d.Width), static_cast<int>(d.Height),
                                                  gx * (static_cast<int>(d.Width) - 1) / (kPicW - 1), gy * (static_cast<int>(d.Height) - 1) / (kPicH - 1));
                            lo = std::min(lo, a);
                            hi = std::max(hi, a);
                            rows[gy].push_back(a > 128 ? '#' : '.');
                        }
                    }
                    t->UnlockRect(0);
                    LOG_INFO(std::format("[WindowProbe] {} texture stage {} alpha {}..{} (top row first, '#' above 128)", tag, stage, lo, hi));
                    if (hi > lo)
                        for (int gy = 0; gy < kPicH; gy++) LOG_INFO(std::format("[WindowProbe] {} tex{} |{}|", tag, stage, rows[gy]));
                } else if (d.Pool == D3DPOOL_DEFAULT) {
                    LOG_INFO(std::format("[WindowProbe] {} texture stage {} cannot be read (default pool)", tag, stage));
                }
            }
        }
        bt->Release();
    }
}


// Brightness (0..255) of a texture pixel, for the formats the window textures use; -1 when the format is not handled
inline int LumaAt(D3DFORMAT f, const unsigned char* base, int pitch, int w, int h, int px, int py) {
    px = std::clamp(px, 0, w - 1);
    py = std::clamp(py, 0, h - 1);
    const unsigned fmt = static_cast<unsigned>(f);
    auto lum = [](int r, int g, int b) { return (r * 77 + g * 150 + b * 29) >> 8; };
    auto c565 = [&](int c, int* r, int* g, int* b) { *r = ((c >> 11) & 31) * 255 / 31; *g = ((c >> 5) & 63) * 255 / 63; *b = (c & 31) * 255 / 31; };
    if (fmt == 0x31545844u || fmt == 0x33545844u || fmt == 0x35545844u) {
        const int bs = fmt == 0x31545844u ? 8 : 16;
        const unsigned char* b = base + (py / 4) * pitch + (px / 4) * bs + (bs - 8);
        const int ix = px & 3, iy = py & 3;
        const int c0 = b[0] | (b[1] << 8), c1 = b[2] | (b[3] << 8);
        int r0, g0, b0, r1, g1, b1;
        c565(c0, &r0, &g0, &b0);
        c565(c1, &r1, &g1, &b1);
        const int idx = (b[4 + iy] >> (2 * ix)) & 3;
        int r, g, bl;
        if (idx == 0) r = r0, g = g0, bl = b0;
        else if (idx == 1) r = r1, g = g1, bl = b1;
        else if (c0 > c1 || fmt != 0x31545844u) {
            if (idx == 2) r = (2 * r0 + r1) / 3, g = (2 * g0 + g1) / 3, bl = (2 * b0 + b1) / 3;
            else r = (r0 + 2 * r1) / 3, g = (g0 + 2 * g1) / 3, bl = (b0 + 2 * b1) / 3;
        } else {
            if (idx == 2) r = (r0 + r1) / 2, g = (g0 + g1) / 2, bl = (b0 + b1) / 2;
            else r = g = bl = 0;
        }
        return lum(r, g, bl);
    }
    if (f == D3DFMT_A8R8G8B8 || f == D3DFMT_X8R8G8B8) {
        const unsigned char* q = base + py * pitch + px * 4;
        return lum(q[2], q[1], q[0]);
    }
    return -1;
}

// A picture of each new texture bound for a window draw (at least 32 pixels each way), as brightness: where the frame and the bars are
inline void TextureLumaPictures(IDirect3DDevice9* dev, const std::string& tag) {
    for (DWORD stage = 0; stage < 4; stage++) {
        IDirect3DBaseTexture9* bt = nullptr;
        if (FAILED(dev->GetTexture(stage, &bt)) || !bt) continue;
        if (bt->GetType() == D3DRTYPE_TEXTURE && std::find(g.texSeen.begin(), g.texSeen.end(), reinterpret_cast<uintptr_t>(bt)) == g.texSeen.end()) {
            auto* t = static_cast<IDirect3DTexture9*>(bt);
            D3DSURFACE_DESC d{};
            if (SUCCEEDED(t->GetLevelDesc(0, &d)) && d.Width >= 256 && d.Height >= 256) {
                g.texSeen.push_back(reinterpret_cast<uintptr_t>(bt));
                const unsigned fmt = static_cast<unsigned>(d.Format);
                LOG_INFO(std::format("[WindowProbe] {} texture stage {}: {}x{} format {:#x} pool {}", tag, stage, d.Width, d.Height, fmt, static_cast<int>(d.Pool)));
                D3DLOCKED_RECT lr{};
                if (d.Pool != D3DPOOL_DEFAULT && SUCCEEDED(t->LockRect(0, &lr, nullptr, D3DLOCK_READONLY)) && lr.pBits) {
                    static const char kRamp[] = " .:-=+*#%@";
                    std::string rows[kBigH], arows[kBigH];
                    int lo = 255, hi = 0, alo = 255, ahi = 0;
                    bool handled = true;
                    for (int gy = 0; gy < kBigH && handled; gy++) {
                        for (int gx = 0; gx < kBigW; gx++) {
                            const int px = gx * (static_cast<int>(d.Width) - 1) / (kBigW - 1), py = gy * (static_cast<int>(d.Height) - 1) / (kBigH - 1);
                            const int l = LumaAt(d.Format, static_cast<const unsigned char*>(lr.pBits), lr.Pitch, static_cast<int>(d.Width), static_cast<int>(d.Height), px, py);
                            if (l < 0) { handled = false; break; }
                            const int a = AlphaAt(d.Format, static_cast<const unsigned char*>(lr.pBits), lr.Pitch, static_cast<int>(d.Width), static_cast<int>(d.Height), px, py);
                            lo = std::min(lo, l), hi = std::max(hi, l), alo = std::min(alo, a), ahi = std::max(ahi, a);
                            rows[gy].push_back(kRamp[std::min(9, l * 10 / 256)]);
                            arows[gy].push_back(kRamp[std::min(9, a * 10 / 256)]);
                        }
                    }
                    t->UnlockRect(0);
                    if (handled) {
                        LOG_INFO(std::format("[WindowProbe] {} texture stage {} brightness {}..{} alpha {}..{} (top row first, ' ' dark to '@' bright; brightness then alpha)", tag, stage, lo, hi, alo, ahi));
                        for (int gy = 0; gy < kBigH; gy++) LOG_INFO(std::format("[WindowProbe] {} lum{} |{}|", tag, stage, rows[gy]));
                        for (int gy = 0; gy < kBigH; gy++) LOG_INFO(std::format("[WindowProbe] {} alp{} |{}|", tag, stage, arows[gy]));
                    } else {
                        LOG_INFO(std::format("[WindowProbe] {} texture stage {}: format not handled", tag, stage));
                    }
                } else {
                    LOG_INFO(std::format("[WindowProbe] {} texture stage {} cannot be read (default pool)", tag, stage));
                }
            }
        }
        bt->Release();
    }
}

inline D3D9Hooks::HookAction OnDraw(D3D9Hooks::DeviceContext& ctx, D3DPRIMITIVETYPE, INT bvi, UINT minV, UINT numV, UINT start, UINT prims) {
    if (g.logged >= kMaxDraws || g.panes.empty() || GetTickCount64() - g.startTick < kQuietMs) return D3D9Hooks::HookAction::Continue;
    IDirect3DDevice9* dev = ctx.device;
    // The draws of SceneModel parts (objects, windows, doors) carry a light rig whose centre is the object's centre in lot coordinates. A draw is
    // taken when that centre lies at a pane's centre, whatever its shaders are.
    const uintptr_t rig = RigTracker::CurrentRig();
    if (!rig) return D3D9Hooks::HookAction::Continue;
    float rc[3];
    if (!RigCentre(rig, rc)) return D3D9Hooks::HookAction::Continue;
    const float ox = rc[0], oy = rc[1], oz = rc[2];
    int best = -1;
    float bestD = 1e30f;
    for (size_t i = 0; i + 2 < g.panes.size(); i += 3) {
        const float dx = g.panes[i] - ox, dz = g.panes[i + 2] - oz, dy = g.panes[i + 1] - oy;
        if (std::fabs(dy) > 2.0f) continue;
        const float d = std::sqrt(dx * dx + dz * dz);
        if (d < bestD) bestD = d, best = static_cast<int>(i / 3);
    }
    g.rigDraws++;
    if (bestD < g.nearest) g.nearest = bestD;
    if (g.rigDraws % 3000 == 0 && g.summaries < 6) {
        g.summaries++;
        LOG_INFO(std::format("[WindowProbe] {} rig-lit draws so far; the nearest to a pane was {:.2f} m (rig centre x {:.2f} y {:.2f} z {:.2f} for the last)", g.rigDraws, g.nearest, ox, oy, oz));
    }
    if (best < 0 || bestD > kTakeRadius) return D3D9Hooks::HookAction::Continue;
    float w[12] = {};
    dev->GetVertexShaderConstantF(12, w, 3);
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0, stride = 0;
    if (FAILED(dev->GetStreamSource(0, &vb, &off, &stride)) || !vb) return D3D9Hooks::HookAction::Continue;
    g.logged++;
    const uint64_t key = (reinterpret_cast<uintptr_t>(vb) * 1000003ull) ^ (static_cast<uint64_t>(off) << 8) ^ (static_cast<uint64_t>(numV) * 7919ull) ^ (static_cast<uint64_t>(prims) << 40) ^ static_cast<uint64_t>(bvi + 1) * 104729ull;
    const bool fresh = std::find(g.seen.begin(), g.seen.end(), key) == g.seen.end();
    if (fresh) g.seen.push_back(key);
    if (!g.announced) {
        g.announced = true;
        LOG_INFO("[WindowProbe] watching the draws of the window shaders (vs c3f2eb1c windows and 19c6f0b4 doors were seen on Apex; the pixel shader id is logged per draw)");
    }
    UINT rtW = 0, rtH = 0;
    if (IDirect3DSurface9* rt = nullptr; SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) {
        D3DSURFACE_DESC d{};
        if (SUCCEEDED(rt->GetDesc(&d))) rtW = d.Width, rtH = d.Height;
        rt->Release();
    }
    const std::string tag = std::format("#{} at pane {} ({:.2f} away) vs {:08x} ps {:08x}", g.logged, best, bestD, g.curVs, g.curPs);
    LOG_INFO(std::format("[WindowProbe] {} draw: base {} minv {} numv {} start {} prims {} stride {} vb offset {} {}, target {}x{}, rig centre (x {:.2f} y {:.2f} z {:.2f}), c12..c14 rows ({:.2f} {:.2f} {:.2f}) ({:.2f} {:.2f} {:.2f}) ({:.2f} {:.2f} {:.2f})",
                         tag, bvi, minV, numV, start, prims, stride, off, fresh ? "(new mesh)" : "(seen)", rtW, rtH, ox, oy, oz, w[0], w[1], w[2], w[4], w[5], w[6], w[8], w[9], w[10]));
    if (fresh && g.pictures < kMaxPictures && stride >= 8 && stride <= 64 && numV >= 64 && numV < 20000 && prims > 0 && prims < 20000) {
        g.pictures++;
        void* vp = nullptr;
        IDirect3DIndexBuffer9* ib = nullptr;
        void* ip = nullptr;
        D3DINDEXBUFFER_DESC ibd{};
        const UINT first = off + static_cast<UINT>(bvi + static_cast<INT>(minV)) * stride;
        bool ok = SUCCEEDED(vb->Lock(first, numV * stride, &vp, D3DLOCK_READONLY)) && vp;
        if (!ok) LOG_INFO(std::format("[WindowProbe] {} the vertex buffer could not be read", tag));
        bool locked = ok;
        bool ibLocked = false;
        if (ok) {
            ok = SUCCEEDED(dev->GetIndices(&ib)) && ib && SUCCEEDED(ib->GetDesc(&ibd)) && ibd.Format == D3DFMT_INDEX16;
            if (!ok) LOG_INFO(std::format("[WindowProbe] {} the index buffer is missing or not 16-bit (format {})", tag, static_cast<int>(ibd.Format)));
        }
        if (ok) {
            ibLocked = SUCCEEDED(ib->Lock(0, 0, &ip, D3DLOCK_READONLY)) && ip;
            ok = ibLocked;
            if (!ok) LOG_INFO(std::format("[WindowProbe] {} the index buffer could not be read", tag));
        }
        if (ok) {
            std::vector<float> p[3];
            for (auto& v : p) v.resize(numV);
            float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
            bool any = false;
            for (UINT i = 0; i < numV; i++) {
                const short* sp = reinterpret_cast<const short*>(static_cast<const char*>(vp) + static_cast<size_t>(i) * stride);
                const float w = sp[3] == 0 ? 1.0f : static_cast<float>(sp[3]); // (the position is four shorts, the last a scale)
                for (int k = 0; k < 3; k++) {
                    p[k][i] = static_cast<float>(sp[k]) / w;
                    mn[k] = std::min(mn[k], p[k][i]);
                    mx[k] = std::max(mx[k], p[k][i]);
                }
                any = true;
            }
            if (any) {
                LOG_INFO(std::format("[WindowProbe] {} mesh box x {:.3f}..{:.3f} y {:.3f}..{:.3f} z {:.3f}..{:.3f}", tag, mn[0], mx[0], mn[1], mx[1], mn[2], mx[2]));
                // the front is the larger of the horizontal axes (x or z); y is up
                const int h = (mx[0] - mn[0]) >= (mx[2] - mn[2]) ? 0 : 2;
                const float lo[2] = {mn[h], mn[1]}, hi[2] = {mx[h], mx[1]};
                std::vector<uint32_t> idx;
                const unsigned short* ix = static_cast<const unsigned short*>(ip) + start;
                for (UINT i = 0; i < prims * 3; i++) {
                    const uint32_t v = static_cast<uint32_t>(ix[i]) - minV;
                    idx.push_back(v < numV ? v : 0);
                }
                Picture(p[h], p[1], idx, lo, hi, tag);
            }
        }
        if (ibLocked) ib->Unlock();
        if (ib) ib->Release();
        if (locked) vb->Unlock();
    }
    if (fresh && numV <= 8 && stride >= 8 && stride <= 64) { // the corners of a small window draw: raw values, to find where its texture coordinates are
        void* vp = nullptr;
        const UINT first = off + static_cast<UINT>(bvi + static_cast<INT>(minV)) * stride;
        if (SUCCEEDED(vb->Lock(first, numV * stride, &vp, D3DLOCK_READONLY)) && vp) {
            for (UINT i = 0; i < numV && i < 4; i++) {
                const float* f = reinterpret_cast<const float*>(static_cast<const char*>(vp) + static_cast<size_t>(i) * stride);
                std::string line;
                for (UINT k = 0; k < stride / 4 && k < 8; k++) line += std::format(" {:.3f}", f[k]);
                LOG_INFO(std::format("[WindowProbe] {} corner {} (stride {}):{}", tag, i, stride, line));
            }
            vb->Unlock();
        }
    }
    if (g.texPics < 60) {
        const size_t before = g.texSeen.size();
        TextureLumaPictures(dev, tag);
        g.texPics += static_cast<int>(g.texSeen.size() - before);
    }
    vb->Release();
    return D3D9Hooks::HookAction::Continue;
}

inline void Register(const char* name) {
    g = State{};
    g.startTick = GetTickCount64();
    if (!RigTracker::IsInstalled()) RigTracker::Install(); // (the object draw's light rig names the object; Night Lighting may not have installed it)
    D3D9Hooks::RegisterSetPixelShader(name, [](D3D9Hooks::DeviceContext& c, IDirect3DPixelShader9* s) { return OnSetPs(c, s); });
    D3D9Hooks::RegisterSetVertexShader(name, [](D3D9Hooks::DeviceContext& c, IDirect3DVertexShader9* s) { return OnSetVs(c, s); });
    D3D9Hooks::RegisterDrawIndexedPrimitive(name, [](D3D9Hooks::DeviceContext& c, D3DPRIMITIVETYPE t, INT b, UINT mn, UINT nv, UINT st, UINT pr) { return OnDraw(c, t, b, mn, nv, st, pr); });
}

} // namespace WindowProbe
