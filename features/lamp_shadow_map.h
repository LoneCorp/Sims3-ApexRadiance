#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Lamp shadows, step 1 (a test): the object draws of the scene are drawn a second time into a depth map seen from one lit lamp, looking
// straight down, the way ObjectShadows does it from the sun. Nothing is lit or shaded with it yet: every few seconds the map's silhouettes
// (each shader its own colour, Sims green, empty grey) are written to "LampShadowMap.bmp" in the Apex Radiance folder, to check that the real shapes (chair slats,
// Sims) reach the map before the light is made to use it.
//
// Render thread only. Draws made here go straight to the device (CallOriginal*), so no other Apex callback sees them.
#include "apex_log.h"
#include "apex_paths.h"
#include "d3d9_extra_hooks.h"
#include "d3d9_hooks.h"
#include "lot_light_bridge.h"
#include "object_shadows.h"
#include "window_bars.h"
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <string>
#include <vector>

namespace LampShadowMap {

inline constexpr int kMaxLamps = 15; // the shade shader's lamp table (sun_rays_patch.cpp)

constexpr UINT kSize = 1024;
constexpr double kNear = 0.1, kFar = 14.0, kCot = 0.364; // a field of view of 140 degrees
constexpr uint32_t kPickEvery = 30, kPaintEvery = 240;

struct State {
    bool tried = false, ok = false;
    IDirect3DTexture9* depthTex = nullptr;
    IDirect3DSurface9* depth = nullptr;
    IDirect3DTexture9* colTex = nullptr;
    IDirect3DSurface9* col = nullptr;
    bool haveLamp = false;
    float pos[3] = {};
    int nLamps = 0;
    bool haveFurn = false;
    float furn[3] = {}; // where the last furniture draw of the test sat (its world matrix: c12 to c14, translation column)
    float lamps[kMaxLamps][3] = {}; // the lit lights nearest the target across the floor, nearest first
    int type = 0;
    double sm[16] = {}; // world -> the lamp's clip space, rows
    uint32_t frame = 0, mapFrame = 0xFFFFFFFFu, paintFrame = 0xFFFFFFFFu;
    uint32_t draws = 0, simDraws = 0;
    int listed = 0;
    struct Leg {
        uint32_t vs, colour, draws, tris;
        bool known;
        std::string regs;
    };
    std::vector<Leg> legend; // what the frame that painted the picture drew, by vertex shader
};
inline State s;

// POD only (SEH): a lit, alive light's type, room, head position and colour
inline bool ReadLight(uintptr_t L, int* type, int* room, float pos[3], float col[3]) {
    __try {
        const BYTE f = *reinterpret_cast<const BYTE*>(L + 0x100);
        if (!(f & 0x01) || !(f & 0x20)) return false;
        *type = *reinterpret_cast<const int*>(L + 0xB0);
        *room = *reinterpret_cast<const int*>(L + 0x08);
        std::memcpy(pos, reinterpret_cast<const void*>(L + 0x120), 12);
        std::memcpy(col, reinterpret_cast<const void*>(L + 0xF0), 12);
        return std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline void Release() {
    auto rel = [](auto*& p) { if (p) p->Release(); p = nullptr; };
    rel(s.depth);
    rel(s.col);
    rel(s.depthTex);
    rel(s.colTex);
    s.tried = s.ok = s.haveLamp = false;
    s.mapFrame = s.paintFrame = 0xFFFFFFFFu;
}

inline bool Create(IDirect3DDevice9* dev) {
    if (s.tried) return s.ok;
    s.tried = true;
    const bool ok = SUCCEEDED(dev->CreateTexture(kSize, kSize, 1, D3DUSAGE_DEPTHSTENCIL, ObjectShadows::kIntz, D3DPOOL_DEFAULT, &s.depthTex, nullptr)) && s.depthTex &&
                    SUCCEEDED(s.depthTex->GetSurfaceLevel(0, &s.depth)) && s.depth &&
                    SUCCEEDED(dev->CreateTexture(kSize, kSize, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &s.colTex, nullptr)) && s.colTex &&
                    SUCCEEDED(s.colTex->GetSurfaceLevel(0, &s.col)) && s.col;
    if (!ok) {
        LOG_WARNING("[LampShadowMap] the lamp's depth map could not be made");
        Release();
        s.tried = true;
        return false;
    }
    s.ok = true;
    LOG_INFO("[LampShadowMap] the lamp's depth map was made (1024 x 1024)");
    return true;
}

// The lit lights nearest the camera's target across the floor (street, window and other outdoor lights left out), up to kMaxLamps
inline void PickLamp() {
    std::vector<uintptr_t> lights;
    if (!LotLightBridge::EnumerateAllLights(lights)) return;
    const double* c = ObjectShadows::s.centre;
    struct Cand {
        double d;
        int type;
        float p[3];
    };
    std::vector<Cand> cands;
    for (const uintptr_t L : lights) {
        int type = 0, room = 0;
        float p[3], col[3];
        if (!ReadLight(L, &type, &room, p, col)) continue;
        const double dx = p[0] - c[0], dy = p[1] - c[1], dz = p[2] - c[2];
        const double d = std::sqrt(dx * dx + dz * dz); // (across the floor: the light over the target, not the nearest in the air)
        if (d > 12.0 || type == 7 || type == 8 || type == 11 || dy < 0.8 || dy > 4.5) continue;
        cands.push_back({d, type, {p[0], p[1], p[2]}});
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
    const int n = static_cast<int>(std::min<size_t>(cands.size(), static_cast<size_t>(kMaxLamps)));
    bool changed = n != s.nLamps;
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 3; k++) changed = changed || s.lamps[i][k] != cands[i].p[k];
        std::memcpy(s.lamps[i], cands[i].p, sizeof cands[i].p);
    }
    s.nLamps = n;
    s.haveLamp = n > 0;
    if (n > 0) {   // the lamp of the depth map test: the nearest light hung high (a ceiling light sees the whole room below it; a floor lamp's picture misses the table)
        size_t pick = 0;
        double bestD = 1e9;
        for (size_t i = 0; i < cands.size(); i++) {
            if (cands[i].p[1] - c[1] < 2.2) continue;
            const double rx = s.haveFurn ? s.furn[0] : c[0], rz = s.haveFurn ? s.furn[2] : c[2];
            const double d2 = (cands[i].p[0] - rx) * (cands[i].p[0] - rx) + (cands[i].p[2] - rz) * (cands[i].p[2] - rz);
            if (d2 < bestD) bestD = d2, pick = i;
        }
        static float lastPos[3] = {};
        if (std::memcmp(lastPos, cands[pick].p, sizeof lastPos) != 0) {
            std::memcpy(lastPos, cands[pick].p, sizeof lastPos);
            LOG_INFO(std::format("[LampShadowMap] the depth map test's light: ({:.2f}, {:.2f}, {:.2f}); furniture last seen at ({:.2f}, {:.2f}, {:.2f}) {}", cands[pick].p[0], cands[pick].p[1], cands[pick].p[2], s.furn[0], s.furn[1], s.furn[2], s.haveFurn ? "" : "(none yet)"));
        }
        s.type = cands[pick].type;
        std::memcpy(s.pos, cands[pick].p, sizeof s.pos);
    }
    if (changed) {
        std::string o;
        for (int i = 0; i < n; i++) o += std::format(" ({:.2f}, {:.2f}, {:.2f}) {:.1f} m across /", cands[i].p[0], cands[i].p[1], cands[i].p[2], cands[i].d);
        LOG_INFO(std::format("[LampShadowMap] the lights the shade works from, for the target ({:.1f}, {:.1f}, {:.1f}):{}", c[0], c[1], c[2], o));
    }
}

inline void FrameMatrix() {
    const double A = kFar / (kFar - kNear);
    for (double& v : s.sm) v = 0.0;
    s.sm[0] = kCot, s.sm[3] = -kCot * s.pos[0];
    s.sm[6] = kCot, s.sm[7] = -kCot * s.pos[2];
    s.sm[9] = -A, s.sm[11] = A * (s.pos[1] - kNear);
    s.sm[13] = -1.0, s.sm[15] = s.pos[1];
}

// A scene draw of an object, drawn again into the lamp's map with its clip matrix taken to the lamp's clip space
// regs: the first registers of the blocks of four that hold the camera's matrix (or a clip matrix) in this draw; every one of them is given the lamp's matrix
inline void Replay(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, INT bvi, UINT minV, UINT numV, UINT start, UINT prims, const int* regs, int nRegs, uint32_t colour, const double* ivp) {
    if (!Create(dev)) return;
    if (s.mapFrame != s.frame) FrameMatrix();
    if (nRegs <= 0 || nRegs > 8) return;
    float cur[8][16] = {}, nf[8][16] = {};
    for (int n = 0; n < nRegs; n++) {
        if (FAILED(dev->GetVertexShaderConstantF(static_cast<UINT>(regs[n]), cur[n], 4))) return;
        double T[16];
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                double a = 0;
                for (int k = 0; k < 4; k++) a += ivp[i * 4 + k] * cur[n][k * 4 + j];
                T[i * 4 + j] = a;
            }
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                double a = 0;
                for (int k = 0; k < 4; k++) a += s.sm[i * 4 + k] * T[k * 4 + j];
                nf[n][i * 4 + j] = static_cast<float>(a);
                if (!std::isfinite(nf[n][i * 4 + j])) return;
            }
    }
    D3D9Hooks::SettleDeferredShaders(dev);
    IDirect3DSurface9 *rt0 = nullptr, *ds0 = nullptr;
    IDirect3DPixelShader9* ps0 = D3D9Hooks::BoundPixelShader(dev);
    if (ps0) ps0->AddRef();
    D3DVIEWPORT9 vp0{};
    if (FAILED(dev->GetRenderTarget(0, &rt0)) || !rt0 || FAILED(dev->GetViewport(&vp0))) {
        if (rt0) rt0->Release();
        if (ps0) ps0->Release();
        return;
    }
    (void)ExtraHooks::RawGetDepthStencilSurface(dev, &ds0);
    {
        ObjectShadows::StateGuard guard(dev);
        D3D9Hooks::CallOriginalSetRenderTarget(dev, 0, s.col);
        ExtraHooks::RawSetDepthStencilSurface(dev, s.depth);
        const D3DVIEWPORT9 vpMap = {0, 0, kSize, kSize, 0.0f, 1.0f};
        D3D9Hooks::CallOriginalSetViewport(dev, &vpMap);
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_DEPTHBIAS, 0);
        dev->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
        dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        const bool paint = (s.frame % kPaintEvery) == 5;
        if (s.mapFrame != s.frame) {
            s.mapFrame = s.frame;
            s.draws = s.simDraws = 0;
            if (paint) s.legend.clear();
            dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | (paint ? D3DCLEAR_TARGET : 0), 0xFF202020u, 1.0f, 0);
        }
        DWORD tf0 = 0, cop0 = 0, ca10 = 0, aop0 = 0, cop1 = 0, cw0 = 0;
        dev->GetRenderState(D3DRS_COLORWRITEENABLE, &cw0);
        if (paint) {
            s.paintFrame = s.frame;
            dev->GetRenderState(D3DRS_TEXTUREFACTOR, &tf0);
            dev->GetTextureStageState(0, D3DTSS_COLOROP, &cop0);
            dev->GetTextureStageState(0, D3DTSS_COLORARG1, &ca10);
            dev->GetTextureStageState(0, D3DTSS_ALPHAOP, &aop0);
            dev->GetTextureStageState(1, D3DTSS_COLOROP, &cop1);
            dev->SetRenderState(D3DRS_TEXTUREFACTOR, colour);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
            dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
            dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        } else {
            dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
        }
        D3D9Hooks::CallOriginalSetPixelShader(dev, nullptr);
        for (int n = 0; n < nRegs; n++) D3D9Hooks::CallOriginalSetVertexShaderConstantF(dev, static_cast<UINT>(regs[n]), nf[n], 4);
        ObjectShadows::DrawEachInstance(dev, type, bvi, minV, numV, start, prims);
        if (paint) {
            dev->SetRenderState(D3DRS_TEXTUREFACTOR, tf0);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, cop0);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, ca10);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, aop0);
            dev->SetTextureStageState(1, D3DTSS_COLOROP, cop1);
        }
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, cw0);
        for (int n = 0; n < nRegs; n++) D3D9Hooks::CallOriginalSetVertexShaderConstantF(dev, static_cast<UINT>(regs[n]), cur[n], 4);
        D3D9Hooks::CallOriginalSetPixelShader(dev, ps0);
        D3D9Hooks::CallOriginalSetRenderTarget(dev, 0, rt0);
        ExtraHooks::RawSetDepthStencilSurface(dev, ds0);
        D3D9Hooks::CallOriginalSetViewport(dev, &vp0);
    }
    s.draws++;
    if (colour == 0xFF00FF00u) s.simDraws++;
    if (rt0) rt0->Release();
    if (ds0) ds0->Release();
    if (ps0) ps0->Release();
}

// A draw's clip matrix, searched for in the constants: a block of four registers whose product with the camera's inverse is a world matrix of about unit
// scale near the camera's target (the sun's finder, with a wider range of sizes and distances: the test wants every object near the lamp)
// The shaders the log of the first test showed drawing the dining room's furniture (a table with its set, four chairs of 3360 triangles each): their world matrix is in
// the vertex shader's own constants, so the camera's matrix stands alone in a block of its own. The other shaders that show the same (the Sims' skinned meshes, whole
// pieces of the world) are not taken that way: drawn with the lamp's matrix in place of a bone they come out as wild shapes.
constexpr uint32_t kFurnitureVs[] = {0x109B315Cu, 0x9F20F2E8u};

inline int FindMatrix(IDirect3DDevice9* dev, UINT prims, uint32_t vs) {
    if (prims < 8 || prims > 20000) return -1;
    double ivp[16];
    if (!WindowBars::CameraInverse(ivp)) return -1;
    float k[200 * 4];
    if (FAILED(dev->GetVertexShaderConstantF(0, k, 200))) return -1;
    const double* c = ObjectShadows::s.centre;
    for (int r = 0; r + 4 <= 200; r++) {
        double T[16];
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                double a = 0;
                for (int q = 0; q < 4; q++) a += ivp[i * 4 + q] * k[(r + q) * 4 + j];
                T[i * 4 + j] = a;
            }
        if (std::fabs(T[12]) > 0.02 || std::fabs(T[13]) > 0.02 || std::fabs(T[14]) > 0.02 || std::fabs(T[15] - 1.0) > 0.02) continue;
        bool ok = true;
        for (int q = 0; q < 3 && ok; q++) {
            const double len = std::sqrt(T[q] * T[q] + T[4 + q] * T[4 + q] + T[8 + q] * T[8 + q]);
            ok = len > 0.2 && len < 5.0;
        }
        if (!ok) continue;
        const double dx = T[3] - c[0], dy = T[7] - c[1], dz = T[11] - c[2];
        if (dx * dx + dy * dy + dz * dz < 196.0) return r;
        // the camera's own matrix and nothing else: the draw carries world positions in its vertices (furniture drawn instanced), so the lamp's matrix goes in its place
        const bool plain = std::fabs(T[3]) + std::fabs(T[7]) + std::fabs(T[11]) < 0.05 && std::fabs(T[0] - 1.0) + std::fabs(T[5] - 1.0) + std::fabs(T[10] - 1.0) < 0.05;
        bool furniture = false;
        for (const uint32_t f : kFurnitureVs) furniture = furniture || f == vs;
        return (plain && furniture) ? r : -1;
    }
    return -1;
}

// The blocks of four registers that hold the camera's own matrix in this draw (the product with the camera's inverse is the identity): the shaders that keep
// the camera apart from the object's matrix read it from one of them (the draws of the first tests only had the first block that matched replaced)
inline int PlainBlocks(IDirect3DDevice9* dev, const double* ivp, int* regs, int maxRegs, double* bestD = nullptr, int* bestR = nullptr, double* bestT = nullptr) {
    float k[256 * 4];
    if (FAILED(dev->GetVertexShaderConstantF(0, k, 256))) return 0;
    int n = 0;
    double best = 1e9;
    for (int r = 0; r + 4 <= 256 && n < maxRegs; r++) {
        double d = 0, T[16];
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                double a = 0;
                for (int q = 0; q < 4; q++) a += ivp[i * 4 + q] * k[(r + q) * 4 + j];
                T[i * 4 + j] = a;
                if (j < 3 || i == 3) d += std::fabs(a - (i == j ? 1.0 : 0.0)); // (the translation column is free: the game keeps the camera's matrix relative to an origin of its own, so the product is a plain shift)
            }
        if (d < best) {
            best = d;
            if (bestR) *bestR = r;
            if (bestT) std::memcpy(bestT, T, sizeof T);
        }
        if (d < 0.05 && std::fabs(T[3]) + std::fabs(T[7]) + std::fabs(T[11]) < 20000.0) {
            regs[n++] = r;
            r += 3;
        }
    }
    if (bestD) *bestD = best;
    return n;
}

inline uint32_t ColourOf(uint32_t vs) {
    const uint32_t h = vs * 2654435761u;
    const uint32_t r = 90 + ((h >> 4) & 0x9F), g = 90 + ((h >> 12) & 0x6F), b = 90 + ((h >> 20) & 0x9F); // (g capped under 200: never the Sims' pure green)
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

// The game's shadow pass draws the objects that cast shadows: the ones the sun-view map takes are also drawn into the lamp's map, from the game's own shadow matrix
inline void Tap(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, INT bvi, UINT minV, UINT numV, UINT start, UINT prims, int reg, uint32_t vs, const double* ivp) {
    if (!s.haveLamp) return;
    const uint32_t colour = ColourOf(vs ^ 0x5A5A5A5Au); // (another colour than the scene's draws of the same shader)
    Replay(dev, type, bvi, minV, numV, start, prims, &reg, 1, colour, ivp);
    if (s.paintFrame == s.frame) {
        State::Leg* leg = nullptr;
        for (State::Leg& l : s.legend)
            if (l.vs == (vs ^ 0x5A5A5A5Au)) leg = &l;
        if (!leg) leg = &s.legend.emplace_back(State::Leg{vs ^ 0x5A5A5A5Au, colour, 0, 0, true});
        leg->draws++;
        leg->tris += prims;
    }
}

// For the log, once for each of a few big draws with no clip matrix found: its constants c0 to c31 and its streams, to see how the game gives it the camera
inline void DumpUnmatched(IDirect3DDevice9* dev, uint32_t vs, UINT prims) {
    static uint32_t seen[6] = {};
    static int n = 0;
    if (prims < 1500 || n >= 6) return;
    for (int i = 0; i < n; i++)
        if (seen[i] == vs) return;
    seen[n++] = vs;
    float k[32 * 4];
    if (FAILED(dev->GetVertexShaderConstantF(0, k, 32))) return;
    std::string o = std::format("[LampShadowMap] a draw with no clip matrix found: vertex shader {:08x}, {} triangles; streams:", vs, prims);
    for (UINT st = 0; st < 4; st++) {
        IDirect3DVertexBuffer9* vb = nullptr;
        UINT off = 0, stride = 0, fq = 0;
        dev->GetStreamSourceFreq(st, &fq);
        if (SUCCEEDED(dev->GetStreamSource(st, &vb, &off, &stride)) && vb) {
            o += std::format(" [{} stride {} freq {:x}]", st, stride, fq);
            vb->Release();
        }
    }
    o += "; constants:";
    for (int r = 0; r < 32; r++) o += std::format(" c{} ({:.3f} {:.3f} {:.3f} {:.3f})", r, k[r * 4], k[r * 4 + 1], k[r * 4 + 2], k[r * 4 + 3]);
    LOG_INFO(o);
}

inline D3D9Hooks::HookAction OnDraw(D3D9Hooks::DeviceContext& ctx, D3DPRIMITIVETYPE type, INT bvi, UINT minV, UINT numV, UINT start, UINT prims) {
    if (!s.haveLamp || !ObjectShadows::s.wanted || !ObjectShadows::s.haveInputs || !ObjectShadows::s.sceneRt || type != D3DPT_TRIANGLELIST) return D3D9Hooks::HookAction::Continue;
    const uint32_t vs = WindowBars::CurVs();
    if (vs == 0 || vs == WindowBars::kWindowVs || vs == 0x7CE2A871u) return D3D9Hooks::HookAction::Continue; // (7ce2a871 draws the game's soft shadow decals under objects: flat boxes)
    {   // for the log: which shaders draw objects near the camera's target, and where (a 3 x 4 world matrix: orthonormal rows, translation in the fourth column)
        struct Seen { uint32_t vs; int misses; bool logged; };
        static std::vector<Seen> seen;
        Seen* e = nullptr;
        for (Seen& q : seen)
            if (q.vs == vs) e = &q;
        if (!e) e = &seen.emplace_back(Seen{vs, 0, false});
        if (!e->logged && e->misses < 40 && prims >= 20 && seen.size() < 300) {
            float k[256 * 4];
            bool hit = false;
            if (SUCCEEDED(ctx.device->GetVertexShaderConstantF(0, k, 256))) {
                const double* c = ObjectShadows::s.centre;
                for (int r = 0; r + 3 <= 256 && !hit; r++) {
                    const float* m = &k[r * 4];
                    const double n0 = std::sqrt(double(m[0]) * m[0] + double(m[1]) * m[1] + double(m[2]) * m[2]);
                    const double n1 = std::sqrt(double(m[4]) * m[4] + double(m[5]) * m[5] + double(m[6]) * m[6]);
                    const double n2 = std::sqrt(double(m[8]) * m[8] + double(m[9]) * m[9] + double(m[10]) * m[10]);
                    if (std::fabs(n0 - 1.0) > 0.05 || std::fabs(n1 - 1.0) > 0.05 || std::fabs(n2 - 1.0) > 0.05) continue;
                    const double dx = m[3] - c[0], dy = m[7] - c[1], dz = m[11] - c[2];
                    if (std::fabs(dx) < 8.0 && std::fabs(dy) < 4.0 && std::fabs(dz) < 8.0) {
                        hit = true;
                        e->logged = true;
                        LOG_INFO(std::format("[LampShadowMap] a draw near the target: vertex shader {:08x}, {} triangles, world matrix at c{}, position ({:.2f}, {:.2f}, {:.2f})", vs, prims, r, m[3], m[7], m[11]));
                    }
                }
            }
            if (!hit) e->misses++;
        }
    }
    double ivp[16];
    if (!WindowBars::CameraInverse(ivp)) return D3D9Hooks::HookAction::Continue;
    int regs[8];
    int nRegs = 0;
    bool known = false;
    for (const ObjectShadows::Kind& k : ObjectShadows::kKinds)
        if (k.vs == vs) regs[nRegs++] = k.reg, known = true;
    bool furn = false;
    for (const uint32_t f : kFurnitureVs) furn = furn || f == vs;
    if (!known && !furn) return D3D9Hooks::HookAction::Continue; // (the other shaders drew the whole world and the Sims' skinned meshes as wild shapes in the last test)
    {
        int plain[8];
        const int np = PlainBlocks(ctx.device, ivp, plain, 8);
        for (int i = 0; i < np && nRegs < 8; i++) {
            bool dup = false;
            for (int j = 0; j < nRegs; j++) dup = dup || regs[j] == plain[i];
            if (!dup) regs[nRegs++] = plain[i];
        }
    }
    if (nRegs == 0) {
        if (prims >= 1500) {
            static uint32_t seenBest[8] = {};
            static int nb = 0;
            bool seen = false;
            for (int i = 0; i < nb; i++) seen = seen || seenBest[i] == vs;
            if (!seen && nb < 8) {
                seenBest[nb++] = vs;
                int plain[8], br = -1;
                double bd = 0, bt[16] = {};
                PlainBlocks(ctx.device, ivp, plain, 8, &bd, &br, bt);
                std::string t;
                for (int q = 0; q < 16; q++) t += std::format(" {:.3f}", bt[q]);
                LOG_INFO(std::format("[LampShadowMap] vertex shader {:08x}, {} triangles: the block nearest the camera's matrix is c{}, off by {:.3f} in all; its product with the camera's inverse:{}", vs, prims, br, bd, t));
            }
        }
        DumpUnmatched(ctx.device, vs, prims);
        return D3D9Hooks::HookAction::Continue;
    }
    if (furn) {
        float w[12];
        if (SUCCEEDED(ctx.device->GetVertexShaderConstantF(12, w, 3)) && std::isfinite(w[3]) && std::fabs(w[3] - ObjectShadows::s.centre[0]) < 15.0 && std::fabs(w[11] - ObjectShadows::s.centre[2]) < 15.0) {
            s.furn[0] = w[3], s.furn[1] = w[7], s.furn[2] = w[11];
            s.haveFurn = true;
        }
    }
    if (furn) {   // for the log: where this furniture shader keeps the camera's matrix, once for each
        static uint32_t seenF[4] = {};
        static int nf = 0;
        bool seen = false;
        for (int i = 0; i < nf; i++) seen = seen || seenF[i] == vs;
        if (!seen && nf < 4) {
            seenF[nf++] = vs;
            float k[256 * 4];
            std::string o = std::format("[LampShadowMap] furniture shader {:08x}, {} triangles: blocks taken:", vs, prims);
            if (SUCCEEDED(ctx.device->GetVertexShaderConstantF(0, k, 256)))
                for (int n = 0; n < nRegs; n++) {
                    double T[16];
                    for (int i = 0; i < 4; i++)
                        for (int j = 0; j < 4; j++) {
                            double a2 = 0;
                            for (int q = 0; q < 4; q++) a2 += ivp[i * 4 + q] * k[(regs[n] + q) * 4 + j];
                            T[i * 4 + j] = a2;
                        }
                    o += std::format(" c{} (shift {:.2f} {:.2f} {:.2f})", regs[n], T[3], T[7], T[11]);
                }
            LOG_INFO(o);
            {   // the shader's own code, to read which constants its position comes from
                IDirect3DVertexShader9* vsh = nullptr;
                D3D9Hooks::SettleDeferredShaders(ctx.device);
                if (SUCCEEDED(ctx.device->GetVertexShader(&vsh)) && vsh) {
                    UINT size = 0;
                    if (SUCCEEDED(vsh->GetFunction(nullptr, &size)) && size > 0 && size < 200000) {
                        std::vector<uint8_t> code(size);
                        if (SUCCEEDED(vsh->GetFunction(code.data(), &size))) {
                            const std::wstring path = ApexPaths::ApexDirectory() + std::format(L"VsCode_{:08x}.bin", vs);
                            FILE* f = nullptr;
                            if (_wfopen_s(&f, path.c_str(), L"wb") == 0 && f) {
                                fwrite(code.data(), 1, size, f);
                                fclose(f);
                            }
                            LOG_INFO(std::format("[LampShadowMap]   wrote the code of {:08x} ({} bytes)", vs, size));
                        }
                    }
                    vsh->Release();
                }
            }
            if (SUCCEEDED(ctx.device->GetVertexShaderConstantF(0, k, 256)))
                for (const int r : {180, 188, 204, 212, 215}) {
                    std::string t = std::format("[LampShadowMap]   c{}..c{}:", r, r + 3);
                    for (int q = 0; q < 16; q++) t += std::format(" {:.3f}", k[r * 4 + q]);
                    LOG_INFO(t);
                }
        }
    }
    bool isSim = false;
    for (const uint32_t sim : ObjectShadows::kSimVs) isSim = isSim || sim == vs;
    const uint32_t colour = isSim ? 0xFF00FF00u : ColourOf(vs);
    Replay(ctx.device, type, bvi, minV, numV, start, prims, regs, nRegs, colour, ivp);
    if (s.paintFrame == s.frame) {
        State::Leg* leg = nullptr;
        for (State::Leg& l : s.legend)
            if (l.vs == vs) leg = &l;
        if (!leg) {
            leg = &s.legend.emplace_back(State::Leg{vs, colour, 0, 0, known});
            for (int i = 0; i < nRegs; i++) leg->regs += std::format("c{} ", regs[i]);
        }
        leg->draws++;
        leg->tris += prims;
    }
    return D3D9Hooks::HookAction::Continue;
}

// The silhouettes of the frame that has just ended, as a 24-bit bitmap (rows from the bottom)
inline void DumpBitmap(IDirect3DDevice9* dev) {
    if (!s.col || s.paintFrame != s.frame) return;
    IDirect3DSurface9* sys = nullptr;
    if (FAILED(dev->CreateOffscreenPlainSurface(kSize, kSize, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr)) || !sys) return;
    D3DLOCKED_RECT lr{};
    if (FAILED(dev->GetRenderTargetData(s.col, sys)) || FAILED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        sys->Release();
        return;
    }
    std::vector<uint8_t> bmp(54 + static_cast<size_t>(kSize) * kSize * 3, 0);
    const uint32_t bytes = static_cast<uint32_t>(bmp.size()), pix = kSize * kSize * 3, hdr = 54, dib = 40, planes = 1, bpp = 24, width = kSize, height = kSize;
    bmp[0] = 'B', bmp[1] = 'M';
    std::memcpy(&bmp[2], &bytes, 4);
    std::memcpy(&bmp[10], &hdr, 4);
    std::memcpy(&bmp[14], &dib, 4);
    std::memcpy(&bmp[18], &width, 4);
    std::memcpy(&bmp[22], &height, 4);
    std::memcpy(&bmp[26], &planes, 2);
    std::memcpy(&bmp[28], &bpp, 2);
    std::memcpy(&bmp[34], &pix, 4);
    long blue = 0, green = 0;
    for (UINT y = 0; y < kSize; y++) {
        const uint32_t* row = reinterpret_cast<const uint32_t*>(static_cast<const BYTE*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch);
        uint8_t* out = &bmp[54 + static_cast<size_t>(kSize - 1 - y) * kSize * 3];
        for (UINT x = 0; x < kSize; x++) {
            const uint32_t p = row[x];
            out[x * 3 + 0] = static_cast<uint8_t>(p & 0xFF);
            out[x * 3 + 1] = static_cast<uint8_t>((p >> 8) & 0xFF);
            out[x * 3 + 2] = static_cast<uint8_t>((p >> 16) & 0xFF);
            if ((p & 0xFFFFFF) == 0x00FF00) green++;
            else if ((p & 0xFFFFFF) != 0x202020) blue++;
        }
    }
    sys->UnlockRect();
    sys->Release();
    const std::wstring path = ApexPaths::ApexDirectory() + L"LampShadowMap.bmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") == 0 && f) {
        fwrite(bmp.data(), 1, bmp.size(), f);
        fclose(f);
    }
    std::sort(s.legend.begin(), s.legend.end(), [](const State::Leg& a, const State::Leg& b) { return a.tris > b.tris; });
    std::string leg;
    for (const State::Leg& l : s.legend) leg += std::format(" {:08x} = #{:06x}: {} draws {} tris{}, matrices at {}/", l.vs, l.colour & 0xFFFFFFu, l.draws, l.tris, l.known ? " (known)" : "", l.regs);
    LOG_INFO(std::format("[LampShadowMap] the shaders drawn into that picture, by colour:{}", leg));
    LOG_INFO(std::format("[LampShadowMap] wrote LampShadowMap.bmp: lamp type {} at ({:.2f}, {:.2f}, {:.2f}), {} object draws ({} of Sims) in the map, {} object texels, {} Sim texels; the picture looks straight down, x to the right, the lamp's z downwards",
                         s.type, s.pos[0], s.pos[1], s.pos[2], s.draws, s.simDraws, blue, green));
}

inline D3D9Hooks::HookAction OnPresent(D3D9Hooks::DeviceContext& ctx, const RECT*, const RECT*, HWND, const RGNDATA*) {
    if (ObjectShadows::s.wanted && ObjectShadows::s.haveInputs) {
        DumpBitmap(ctx.device);
        if (s.frame % kPickEvery == 0) PickLamp();
    }
    s.frame++;
    return D3D9Hooks::HookAction::Continue;
}

// The lamp the shade pass works from is picked every half second or so; the draws of the earlier depth map test (Replay, Tap, OnDraw above) are not hooked
inline void Register(const char* name) {
    D3D9Hooks::RegisterPresent(name, [](D3D9Hooks::DeviceContext& c, const RECT* a, const RECT* b, HWND h, const RGNDATA* r) { return OnPresent(c, a, b, h, r); });
    D3D9Hooks::RegisterDrawIndexedPrimitive(name, [](D3D9Hooks::DeviceContext& c, D3DPRIMITIVETYPE t, INT bv, UINT mn, UINT nv, UINT st, UINT pr) { return OnDraw(c, t, bv, mn, nv, st, pr); });
}

} // namespace LampShadowMap
