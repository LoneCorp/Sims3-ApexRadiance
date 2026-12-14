#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Sun Rays: reads each window's real glass and bars as the game draws it (the method of the TS3Rays mod's AutoWindows step).
// A draw is a window when its vertex shader has the id that mod found for windows on Steam 1.67.2 (FNV-1a over the shader's tokens
// up to the end token; unverified here, so the log says what was seen). Its vertex constants c12..c14 are the model-to-world matrix.
// The mesh is read once (vertex buffer, index buffer) by features/window_mask.h, which turns it into the glass area and a picture of the
// bars; the window's place in the world comes from the matrix at every draw. Only draws into the scene count: the shadow map and the
// game's small preview targets draw the same meshes with other constants.
#include "apex_log.h"
#include "d3d9_hooks.h"
#include "window_mask.h"
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <unordered_map>
#include <vector>

namespace WindowBars {

constexpr uint32_t kWindowVs = 0xC3F2EB1Cu;
constexpr size_t kMaxMeshes = 400, kMaxWindows = 256;
constexpr UINT kMinSceneWidth = 640; // narrower targets are previews

struct Mesh {
    const void* vb = nullptr;
    UINT off = 0, numV = 0, prims = 0;
    WindowMask::Result r;
};

// One window in the world: the glass area's bottom corner `a`, its span `u` along the width and `v` up (metres), and the mesh's bars
struct Window {
    float a[3] = {}, u[3] = {}, v[3] = {};
    size_t mesh = 0;
    ULONGLONG seen = 0;
};

struct State {
    std::unordered_map<const void*, uint32_t> vsHash;
    uint32_t curVs = 0;
    std::vector<Mesh> meshes;
    std::vector<Window> windows;
    uint32_t version = 0; // counts the windows added since the last Reset
    int meshesRead = 0, meshesTurnedDown = 0, draws = 0, logged = 0;
    ULONGLONG lastLog = 0;
};
inline State g;

inline const std::vector<Window>& Windows() { return g.windows; }
inline const WindowMask::Result& MeshOf(const Window& w) { return g.meshes[w.mesh].r; }
inline uint32_t Version() { return g.version; }
// The windows of the last lot are dropped (their meshes stay: a mesh is the same on any lot)
inline void Reset() {
    g.windows.clear();
    g.version++;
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

inline uint32_t IdOf(IDirect3DVertexShader9* s) {
    UINT size = 0;
    if (FAILED(s->GetFunction(nullptr, &size)) || size < 8 || size > (1u << 20)) return 0;
    std::vector<DWORD> tokens((size + 3) / 4, 0);
    UINT got = size;
    if (FAILED(s->GetFunction(tokens.data(), &got))) return 0;
    return HashTokens(tokens);
}

inline D3D9Hooks::HookAction OnSetVs(D3D9Hooks::DeviceContext&, IDirect3DVertexShader9* s) {
    if (!s) {
        g.curVs = 0;
        return D3D9Hooks::HookAction::Continue;
    }
    auto it = g.vsHash.find(s);
    if (it == g.vsHash.end()) {
        if (g.vsHash.size() > 8192) g.vsHash.clear(); // (an address a shader left may be reused)
        it = g.vsHash.emplace(s, IdOf(s)).first;
        if (it->second == kWindowVs) LOG_INFO("[WindowBars] the window vertex shader id was seen (c3f2eb1c, unverified id)");
    }
    g.curVs = it->second;
    return D3D9Hooks::HookAction::Continue;
}

// The mesh of this draw: read once, then remembered (also when it is no window, so it is not read again)
inline Mesh* MeshFor(IDirect3DDevice9* dev, IDirect3DVertexBuffer9* vb, UINT off, UINT stride, INT bvi, UINT minV, UINT numV, UINT start, UINT prims) {
    const UINT first = off + static_cast<UINT>(bvi + static_cast<INT>(minV)) * stride;
    for (Mesh& m : g.meshes)
        if (m.vb == vb && m.off == first && m.numV == numV && m.prims == prims) return &m;
    if (g.meshes.size() >= kMaxMeshes) { // (the windows point at meshes by position, so both start over)
        g.meshes.clear();
        g.windows.clear();
        g.version++;
    }
    Mesh m;
    m.vb = vb, m.off = first, m.numV = numV, m.prims = prims;
    if (stride >= 8 && stride <= 64 && numV >= 3 && numV <= 4096 && prims > 0 && prims <= 4000) {
        void* vp = nullptr;
        IDirect3DIndexBuffer9* ib = nullptr;
        D3DINDEXBUFFER_DESC ibd{};
        if (SUCCEEDED(dev->GetIndices(&ib)) && ib && SUCCEEDED(ib->GetDesc(&ibd)) && ibd.Format == D3DFMT_INDEX16 && SUCCEEDED(vb->Lock(first, numV * stride, &vp, D3DLOCK_READONLY)) && vp) {
            void* ip = nullptr;
            if (SUCCEEDED(ib->Lock(start * 2, prims * 3 * 2, &ip, D3DLOCK_READONLY)) && ip) {
                std::vector<uint16_t> idx(static_cast<size_t>(prims) * 3);
                const uint16_t* src = static_cast<const uint16_t*>(ip);
                for (size_t i = 0; i < idx.size(); i++) idx[i] = src[i] >= minV ? static_cast<uint16_t>(src[i] - minV) : static_cast<uint16_t>(0xFFFF);
                m.r = WindowMask::Analyse(static_cast<const unsigned char*>(vp), stride, numV, idx.data(), prims);
                ib->Unlock();
            }
            vb->Unlock();
        }
        if (ib) ib->Release();
    }
    if (m.r.ok) g.meshesRead++;
    else g.meshesTurnedDown++;
    g.meshes.push_back(std::move(m));
    return &g.meshes.back();
}

inline D3D9Hooks::HookAction OnDraw(D3D9Hooks::DeviceContext& ctx, D3DPRIMITIVETYPE, INT bvi, UINT minV, UINT numV, UINT start, UINT prims) {
    if (g.curVs != kWindowVs || prims == 230) return D3D9Hooks::HookAction::Continue; // (230 triangles: the blinds' mesh)
    IDirect3DDevice9* dev = ctx.device;
    if (IDirect3DSurface9* rt = nullptr; SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) {
        D3DSURFACE_DESC d{};
        const bool ok = SUCCEEDED(rt->GetDesc(&d)) && d.Width >= kMinSceneWidth && d.Width != d.Height; // the shadow map is square
        rt->Release();
        if (!ok) return D3D9Hooks::HookAction::Continue;
    } else {
        return D3D9Hooks::HookAction::Continue;
    }
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0, stride = 0;
    if (FAILED(dev->GetStreamSource(0, &vb, &off, &stride)) || !vb) return D3D9Hooks::HookAction::Continue;
    g.draws++;
    Mesh* m = MeshFor(dev, vb, off, stride, bvi, minV, numV, start, prims);
    if (m->r.ok) {
        float c[12] = {};
        dev->GetVertexShaderConstantF(12, c, 3); // the model-to-world matrix, one row per register: x' = c12 . (x y z 1)
        const WindowMask::Result& r = m->r;
        double p[3] = {r.mn[0], r.mn[1], r.mn[2]};
        p[r.t] = 0.5 * (r.mn[r.t] + r.mx[r.t]);
        const double da = r.mx[r.a] - r.mn[r.a], db = r.mx[r.b] - r.mn[r.b];
        float o[3], u[3], v[3];
        bool good = true;
        for (int k = 0; k < 3; k++) {
            const float* row = c + k * 4;
            const float ok_ = static_cast<float>(row[0] * p[0] + row[1] * p[1] + row[2] * p[2] + row[3]);
            const float uk = static_cast<float>(row[r.a] * da), vk = static_cast<float>(row[r.b] * db);
            o[k] = ok_ + uk * r.gx0 + vk * r.gy0; // the glass area's corner
            u[k] = uk * (r.gx1 - r.gx0);
            v[k] = vk * (r.gy1 - r.gy0);
            good = good && std::isfinite(o[k]) && std::isfinite(u[k]) && std::isfinite(v[k]) && std::fabs(o[k]) < 1e5f;
        }
        const float lu = u[0] * u[0] + u[1] * u[1] + u[2] * u[2], lv = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
        if (good && lu >= 0.04f && lu <= 64.0f && lv >= 0.04f && lv <= 64.0f) {
            const size_t mi = static_cast<size_t>(m - g.meshes.data());
            const float cx = o[0] + 0.5f * (u[0] + v[0]), cy = o[1] + 0.5f * (u[1] + v[1]), cz = o[2] + 0.5f * (u[2] + v[2]);
            Window* w = nullptr;
            for (Window& e : g.windows) {
                const float dx = e.a[0] + 0.5f * (e.u[0] + e.v[0]) - cx, dy = e.a[1] + 0.5f * (e.u[1] + e.v[1]) - cy, dz = e.a[2] + 0.5f * (e.u[2] + e.v[2]) - cz;
                if (dx * dx + dy * dy + dz * dz < 0.1f * 0.1f && e.mesh == mi) {
                    w = &e;
                    break;
                }
            }
            if (!w) {
                if (g.windows.size() >= kMaxWindows) g.windows.erase(g.windows.begin());
                g.windows.emplace_back();
                w = &g.windows.back();
                for (int k = 0; k < 3; k++) w->a[k] = o[k], w->u[k] = u[k], w->v[k] = v[k];
                w->mesh = mi;
                g.version++;
                if (g.logged < 12) {
                    g.logged++;
                    LOG_INFO(std::format("[WindowBars] window {} read: glass {:.2f} m wide, {:.2f} m high at ({:.2f} {:.2f} {:.2f}), mesh {} vertices {} triangles, {:.0f}% of its box open", g.windows.size(),
                                         std::sqrt(lu), std::sqrt(lv), cx, cy, cz, numV, prims, r.openShare * 100.0f));
                }
            }
            w->seen = GetTickCount64();
        }
    }
    vb->Release();
    const ULONGLONG now = GetTickCount64();
    if (now - g.lastLog > 60000) {
        g.lastLog = now;
        LOG_INFO(std::format("[WindowBars] {} windows known; {} meshes read, {} turned down (not a window or unreadable), {} window draws seen", g.windows.size(), g.meshesRead, g.meshesTurnedDown, g.draws));
    }
    return D3D9Hooks::HookAction::Continue;
}

inline void Register(const char* name) {
    g = State{};
    D3D9Hooks::RegisterSetVertexShader(name, [](D3D9Hooks::DeviceContext& c, IDirect3DVertexShader9* s) { return OnSetVs(c, s); });
    D3D9Hooks::RegisterDrawIndexedPrimitive(name, [](D3D9Hooks::DeviceContext& c, D3DPRIMITIVETYPE t, INT b, UINT mn, UINT nv, UINT st, UINT pr) { return OnDraw(c, t, b, mn, nv, st, pr); });
}

} // namespace WindowBars
