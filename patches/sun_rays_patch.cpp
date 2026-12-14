// Sun Rays (phase 2: plain windows, no occlusion)
//
// Sunlight through the glazed openings of the active lot, drawn as bright patches on the surfaces the camera sees
// (docs/features/sun-rays.md). Phase 2 draws the patch of every glazed opening with no roof, wall or furniture test and
// leaves the game's own window glow in place; later phases add them.
//
// How it works:
//  - The openings come from the occluder lot that Real-time outdoor lamps keeps for its shadows (RtOutdoorLamps::ProxyLot,
//    built from the story grids), turned into world-space quads by features/sun_windows.h (tested offline,
//    tools/sun_windows_test). They are read again only when the lot's generation changes.
//  - The sun's direction and light colour are read from the game's sky object every frame (Steam 1.67.2; the field
//    offsets are the daylight probe's and are unverified, see the feature page).
//  - One post-scene pass (PostScene::kSunRays, after Ambient Occlusion and before Edge Smoothing): each pixel's world
//    position is rebuilt from the shared scene depth and the camera, its ray toward the sun is tested against each
//    opening's rectangle, and the result multiplies the picture by (1 + patch), so textures and colours keep their detail.
//  - Only the handful of states the pass touches are saved and restored.
//
// Part of Apex Radiance. Credits: @loinyx

#include "patch_base.h"
#include "apex_version.h"
#include "apex_log.h"
#include "d3d9_hooks.h"
#include "d3d9_extra_hooks.h"
#include "depth_share.h"
#include "post_scene.h"
#include "world_session.h"
#include "shader_cache.h"
#include "game_addresses.h"
#include "night_level.h"
#include "rt_outdoor_lamps.h"
#include "sun_windows.h"
#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <string>

namespace {

constexpr const char* kLogName = "[SunRays]";

struct Params {
    float intensity = 1.0f;
    float reach = 6.0f;     // m: how far behind a window the patch can land (no wall test yet: the sun does not cross a house)
    float softEdge = 0.05f; // m: the soft rim of a patch
    int debug = 0;          // 0 off, 1 paint the patch hard (both sun sides, no facing test), 2 paint the window shapes where the surface touches them, 3 paint a world-position grid on every surface, 4 paint a column around each opening's centre
    int source = 0;         // 0 = the glass panes, 1 = the wall openings
};

struct State {
    Params p;
    IDirect3DPixelShader9* ps = nullptr;
    std::string status = "Off";
    uint32_t lotGen = 0;
    int rowCount = 0;                 // the rows in use (the source chosen; panes fall back to wall openings when the lot has no sized pane)
    int paneCount = 0, edgeCount = 0;
    SunWindows::Row panesRows[SunWindows::kMaxRows], edgeRows[SunWindows::kMaxRows];
    const SunWindows::Row* rows = nullptr;
    uint64_t lastLog = 0;
    bool shaderFailed = false;
};
State g;

// The pass: ps_3_0, one full-screen quad. c0..c3 the inverse view-projection rows, c4 the sun (xyz toward it, w the soft rim),
// c5 the light (rgb x intensity, w the opening count), c6 the camera (xyz, w the reach), c7.. the openings, 48 of each of N, U, V
// and X (SunWindows::Pack: everything that does not depend on the pixel is worked out on the CPU).
const char kShaderSource[] = R"HLSL(
sampler2D sDepth : register(s0);
float4 cInv[4] : register(c0);
float4 cSun : register(c4);
float4 cCol : register(c5);
float4 cEye : register(c6);
float4 cDbg : register(c199);
float4 cN[48] : register(c7);
float4 cU[48] : register(c55);
float4 cV[48] : register(c103);
float4 cX[48] : register(c151);

float Ramp(float d, float e) { return saturate(d / e + 0.5); }

float4 main(float2 uv : TEXCOORD0) : COLOR {
    float d0 = tex2D(sDepth, uv).r;
    float notSky = step(d0, 0.99999); // the sky has no surface (no early exit: the derivatives below need every pixel)
    float d = min(d0, 0.99998);
    float4 n4 = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    float4 w = float4(dot(cInv[0], n4), dot(cInv[1], n4), dot(cInv[2], n4), dot(cInv[3], n4));
    float3 P = w.xyz / w.w;
    float3 N = normalize(cross(ddx(P), ddy(P)));
    if (dot(N, cEye.xyz - P) < 0.0) N = -N; // facing the camera
    float ndl = saturate(dot(N, cSun.xyz));
    float lit = 0.0;
    int count = (int)cCol.w;
    [loop] for (int i = 0; i < 48; i++) {
        if (i >= count) break;
        float t = cN[i].w - dot(cN[i].xyz, P); // distance along the sun ray to the opening's plane
        float tt = cDbg.x > 1.5 ? abs(t) - 0.15 : (cDbg.x > 0.5 ? abs(t) - cEye.w : -1.0);
        if ((cDbg.x > 0.5 && tt < 0.0) || (t > 0.0 && t < cEye.w)) {
            float su = dot(P, cU[i].xyz) + cU[i].w + t * cX[i].x;
            float sv = dot(P, cV[i].xyz) + cV[i].w + t * cX[i].y;
            float h = Ramp(su, cSun.w) * Ramp(cX[i].z - su, cSun.w) * Ramp(sv, cSun.w) * Ramp(cX[i].w - sv, cSun.w);
            lit = max(lit, h);
        }
    }
    if (cDbg.x > 3.5) { // each opening's centre (in cN.xyz): a vertical column of 1.5 m around it; green within 1 m of its height, red above, blue below
        float3 col = float3(0, 0, 0);
        for (int k = 0; k < 48; k++) {
            if (k >= count) break;
            float3 dd = P - cN[k].xyz;
            if (dot(dd.xz, dd.xz) < 2.25) col = abs(dd.y) < 1.0 ? float3(0, 1, 0) : (dd.y > 0.0 ? float3(1, 0, 0) : float3(0, 0, 1));
        }
        return float4(col * notSky, 0.0);
    }
    if (cDbg.x > 2.5) return float4(frac(P.x * 0.5), frac(P.y * 0.5), frac(P.z * 0.5), 0.0) * notSky;
    if (cDbg.x > 0.5) return float4(lit * notSky, 0.0, lit * notSky, 0.0);
    return float4(cCol.rgb * (lit * ndl * notSky), 1.0);
}
)HLSL";

ShaderCache::Id AddShader() {
    ShaderCache::Desc d;
    d.tag = "SunRays PatchPS";
    d.source = kShaderSource;
    d.sourceName = "sun_rays.hlsl";
    d.entry = "main";
    d.target = "ps_3_0";
    d.flags = D3DCOMPILE_OPTIMIZATION_LEVEL3;
    d.priority = 1;
    return ShaderCache::Add(std::move(d));
}
const ShaderCache::Id kPatchPsId = AddShader();

constexpr UINT kConsts = 200; // c0..c199

// ---- the sun (Steam 1.67.2; offsets from the daylight probe, features/daylight_probe.cpp, unverified) ----
struct Sun {
    float dir[3] = {0, 1, 0};
    float col[3] = {1, 1, 1};
    float night = 0;
};

template <typename T> bool Rd(uintptr_t a, T& v) {
    if (a < 0x10000) return false;
    __try {
        v = *reinterpret_cast<const T*>(a);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool ReadSun(Sun& s) {
    const uintptr_t rootPtr = GameAddr::Get(GameAddr::Id::RootPtr);
    uintptr_t root = 0, mgr = 0, back = 0, check = 0;
    if (!rootPtr || !Rd(rootPtr, root) || !root || !Rd(root + 0x1C0, mgr) || !mgr) return false;
    if (!Rd(mgr + 0xD0, back) || back < 0x10000 + 0x210) return false;
    const uintptr_t sky = back - 0x210;
    if (!Rd(sky + 0x1F4, check) || check != mgr) return false;
    float d[4] = {}, c[4] = {};
    for (int i = 0; i < 4; i++)
        if (!Rd(sky + 0x6B0 + 4 * i, d[i]) || !Rd(sky + 0x800 + 4 * i, c[i])) return false;
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(len > 0.5f) || !std::isfinite(len)) return false;
    for (int i = 0; i < 3; i++) s.dir[i] = d[i] / len;
    if (s.dir[1] < 0.0f) // the direction to the sun, whichever way the game stores it: up
        for (float& x : s.dir) x = -x;
    const float m = std::max({c[0], c[1], c[2]});
    for (int i = 0; i < 3; i++) s.col[i] = m > 1e-4f && std::isfinite(m) ? std::max(c[i], 0.0f) / m : 1.0f;
    if (!NightLevel::Read(mgr, s.night)) s.night = 0.0f;
    return true;
}

// ---- the camera ----
bool Invert(const float in[4][4], double out[4][4]) {
    double m[4][8];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) m[i][j] = in[i][j], m[i][j + 4] = i == j;
    for (int c = 0; c < 4; c++) {
        int best = c;
        for (int r = c + 1; r < 4; r++)
            if (std::fabs(m[r][c]) > std::fabs(m[best][c])) best = r;
        if (std::fabs(m[best][c]) < 1e-12) return false;
        for (int j = 0; j < 8; j++) std::swap(m[c][j], m[best][j]);
        const double dv = m[c][c];
        for (int j = 0; j < 8; j++) m[c][j] /= dv;
        for (int r = 0; r < 4; r++) {
            if (r == c) continue;
            const double k = m[r][c];
            for (int j = 0; j < 8; j++) m[r][j] -= k * m[c][j];
        }
    }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) out[i][j] = m[i][j + 4];
    return true;
}

// ---- state save and restore (only what the pass touches) ----
constexpr D3DRENDERSTATETYPE kRenderStates[] = {D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_SRCBLEND,
                                                D3DRS_DESTBLEND, D3DRS_BLENDOP, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_CULLMODE,
                                                D3DRS_SCISSORTESTENABLE, D3DRS_FOGENABLE, D3DRS_SRGBWRITEENABLE, D3DRS_CLIPPLANEENABLE, D3DRS_COLORWRITEENABLE};
constexpr D3DSAMPLERSTATETYPE kSamplerStates[] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER, D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV, D3DSAMP_SRGBTEXTURE};
constexpr int kRS = static_cast<int>(sizeof(kRenderStates) / sizeof(kRenderStates[0]));
constexpr int kSS = static_cast<int>(sizeof(kSamplerStates) / sizeof(kSamplerStates[0]));

template <typename T> void SafeRelease(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

struct SavedState {
    IDirect3DSurface9 *rt0 = nullptr, *ds = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DVertexDeclaration9* decl = nullptr;
    DWORD fvf = 0;
    IDirect3DVertexBuffer9* stream0 = nullptr;
    UINT stream0Offset = 0, stream0Stride = 0;
    IDirect3DBaseTexture9* tex0 = nullptr;
    DWORD rs[kRS] = {};
    DWORD ss[kSS] = {};
    float psConst[kConsts * 4] = {};
    D3DVIEWPORT9 viewport{};
    IDirect3DDevice9* capturedDevice = nullptr;
    SavedState() = default;
    SavedState(const SavedState&) = delete;
    SavedState& operator=(const SavedState&) = delete;
    ~SavedState() {
        if (capturedDevice) Restore(capturedDevice);
        else Release();
    }

    bool Capture(IDirect3DDevice9* dev) {
        D3D9Hooks::SettleDeferredShaders(dev);
        bool ok = SUCCEEDED(dev->GetRenderTarget(0, &rt0)) && rt0;
        const HRESULT depthResult = ExtraHooks::RawGetDepthStencilSurface(dev, &ds);
        ok &= SUCCEEDED(depthResult) || (depthResult == D3DERR_NOTFOUND && !ds);
        ok &= SUCCEEDED(dev->GetPixelShader(&ps));
        ok &= SUCCEEDED(dev->GetVertexShader(&vs));
        ok &= SUCCEEDED(dev->GetVertexDeclaration(&decl));
        ok &= SUCCEEDED(dev->GetFVF(&fvf));
        ExtraHooks::UseVertexInputSetLast(decl, fvf);
        ok &= SUCCEEDED(dev->GetStreamSource(0, &stream0, &stream0Offset, &stream0Stride));
        ok &= SUCCEEDED(dev->GetTexture(0, &tex0));
        for (int i = 0; i < kSS; i++) ok &= SUCCEEDED(dev->GetSamplerState(0, kSamplerStates[i], &ss[i]));
        for (int i = 0; i < kRS; i++) ok &= SUCCEEDED(dev->GetRenderState(kRenderStates[i], &rs[i]));
        ok &= SUCCEEDED(dev->GetPixelShaderConstantF(0, psConst, kConsts));
        ok &= SUCCEEDED(dev->GetViewport(&viewport));
        if (!ok) {
            Release();
            return false;
        }
        capturedDevice = dev;
        return true;
    }

    void Restore(IDirect3DDevice9* dev) {
        capturedDevice = nullptr;
        dev->SetRenderTarget(0, rt0); // resets the viewport, so it goes first
        ExtraHooks::RawSetDepthStencilSurface(dev, ds);
        dev->SetTexture(0, tex0);
        for (int i = 0; i < kSS; i++) dev->SetSamplerState(0, kSamplerStates[i], ss[i]);
        for (int i = 0; i < kRS; i++) dev->SetRenderState(kRenderStates[i], rs[i]);
        dev->SetPixelShaderConstantF(0, psConst, kConsts);
        dev->SetPixelShader(ps);
        dev->SetVertexShader(vs);
        if (decl) dev->SetVertexDeclaration(decl);
        else dev->SetFVF(fvf);
        dev->SetStreamSource(0, stream0, stream0Offset, stream0Stride); // DrawPrimitiveUP clears stream 0
        dev->SetViewport(&viewport);
        Release();
    }

    void Release() {
        SafeRelease(rt0);
        SafeRelease(ds);
        SafeRelease(ps);
        SafeRelease(vs);
        SafeRelease(decl);
        SafeRelease(stream0);
        SafeRelease(tex0);
    }
};

struct QuadVertex {
    float x, y, z, rhw, u, v;
};

bool EnsureShader(IDirect3DDevice9* dev) {
    if (g.ps) return true;
    if (g.shaderFailed) return false;
    std::string msg;
    const auto r = ShaderCache::CreatePixelShader(dev, kPatchPsId, &g.ps, &msg);
    if (r != ShaderCache::Result::Ok || !g.ps) {
        g.shaderFailed = true;
        g.status = "The sun patch shader could not be made";
        LOG_WARNING(std::string(kLogName) + " " + g.status + (msg.empty() ? "" : ": " + msg));
        return false;
    }
    return true;
}

void RefreshOpenings() {
    uint32_t gen = 0;
    const auto lot = RtOutdoorLamps::ProxyLot(gen);
    if (!lot) {
        g.rowCount = 0;
        g.rows = nullptr;
        g.lotGen = 0;
        return;
    }
    if (gen != g.lotGen) {
        g.lotGen = gen;
        g.paneCount = SunWindows::BuildPanes(*lot, g.panesRows, SunWindows::kMaxRows);
        g.edgeCount = SunWindows::Build(*lot, g.edgeRows, SunWindows::kMaxRows);
        LOG_INFO(std::format("{} {} glass panes and {} wall openings read (lot generation {})", kLogName, g.paneCount, g.edgeCount, gen));
        for (int i = 0; i < g.paneCount && i < 4; i++) {
            const auto& r = g.panesRows[i];
            LOG_INFO(std::format("{} pane {} centre ({:.2f} {:.2f} {:.2f}) u ({:.2f} {:.2f} {:.2f}) v ({:.2f} {:.2f} {:.2f})", kLogName, i, r.a[0] + 0.5f * (r.u[0] + r.v[0]),
                                 r.a[1] + 0.5f * (r.u[1] + r.v[1]), r.a[2] + 0.5f * (r.u[2] + r.v[2]), r.u[0], r.u[1], r.u[2], r.v[0], r.v[1], r.v[2]));
        }
    }
    // the glass panes when asked and the lot has some; the wall openings otherwise
    const bool panes = g.p.source == 0 && g.paneCount > 0;
    g.rows = panes ? g.panesRows : g.edgeRows;
    g.rowCount = panes ? g.paneCount : g.edgeCount;
}

void SunRaysEffect(IDirect3DDevice9* dev) {
    if (g.p.intensity <= 0.0f || !WorldSession::InWorld()) return;
    IDirect3DTexture9* depth = DepthShare::Texture();
    if (!depth) return;
    IDirect3DSurface9* ds = nullptr;
    ExtraHooks::RawGetDepthStencilSurface(dev, &ds);
    const bool sceneDepth = ds && ds == DepthShare::Surface();
    if (ds) ds->Release();
    if (!sceneDepth) return; // the scene depth must be the one bound now (not a reflection or UI pass)

    RefreshOpenings();
    if (g.rowCount <= 0) {
        g.status = "Waiting for the lot's windows";
        return;
    }
    Sun sun;
    if (!ReadSun(sun)) {
        g.status = "The sky could not be read";
        return;
    }
    // The sun's height and the night level fade the patch in and out (the daylight probe's fields, unverified)
    const float up = std::clamp((sun.dir[1] - 0.05f) / 0.2f, 0.0f, 1.0f);
    const float day = 1.0f - std::clamp(sun.night, 0.0f, 1.0f);
    const float fade = up * up * (3.0f - 2.0f * up) * day;
    g.status = fade > 0.0f ? "Active" : "Night: no sun";
    if (fade <= 0.0f) return;
    float vp[4][4];
    if (!PostScene::CameraViewProj(vp)) return;
    double inv[4][4];
    if (!Invert(vp, inv)) return;
    if (!EnsureShader(dev)) return;

    SavedState saved;
    if (!saved.Capture(dev)) return;
    D3DSURFACE_DESC bd{};
    saved.rt0->GetDesc(&bd);

    float c[kConsts * 4] = {};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) c[i * 4 + j] = static_cast<float>(inv[i][j]);
    for (int j = 0; j < 3; j++) c[16 + j] = sun.dir[j];
    c[19] = g.p.softEdge;
    const float k = g.p.intensity * fade;
    for (int j = 0; j < 3; j++) c[20 + j] = sun.col[j] * k;
    c[23] = static_cast<float>(g.rowCount);
    // the camera: the point that projects to clip (0, 0, 1, 0)
    double e[4];
    for (int i = 0; i < 4; i++) e[i] = inv[i][2];
    if (std::fabs(e[3]) > 1e-12)
        for (int j = 0; j < 3; j++) c[24 + j] = static_cast<float>(e[j] / e[3]);
    c[27] = g.p.reach;
    c[199 * 4] = static_cast<float>(g.p.debug);
    for (int i = 0; i < g.rowCount; i++) {
        const SunWindows::Packed pk = SunWindows::Pack(g.rows[i], sun.dir);
        std::memcpy(&c[(7 + i) * 4], pk.N, sizeof pk.N);
        if (g.p.debug == 4) // the opening's centre in place of its plane, for the column check
            for (int j = 0; j < 3; j++) c[(7 + i) * 4 + j] = g.rows[i].a[j] + 0.5f * (g.rows[i].u[j] + g.rows[i].v[j]);
        std::memcpy(&c[(55 + i) * 4], pk.U, sizeof pk.U);
        std::memcpy(&c[(103 + i) * 4], pk.V, sizeof pk.V);
        std::memcpy(&c[(151 + i) * 4], pk.X, sizeof pk.X);
    }

    ExtraHooks::RawSetDepthStencilSurface(dev, nullptr); // the depth is sampled, so it must not be bound
    dev->SetVertexShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRCBLEND, g.p.debug ? D3DBLEND_ONE : D3DBLEND_DESTCOLOR); // result = dst * patch + dst (debug: plain add)
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetTexture(0, depth);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, 0);
    dev->SetPixelShader(g.ps);
    dev->SetPixelShaderConstantF(0, c, kConsts);
    const D3DVIEWPORT9 vpFull = {0, 0, bd.Width, bd.Height, 0.0f, 1.0f};
    dev->SetViewport(&vpFull);
    const float x1 = static_cast<float>(bd.Width) - 0.5f, y1 = static_cast<float>(bd.Height) - 0.5f;
    const QuadVertex quad[4] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {x1, -0.5f, 0, 1, 1, 0}, {-0.5f, y1, 0, 1, 0, 1}, {x1, y1, 0, 1, 1, 1}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(QuadVertex));

    const uint64_t now = GetTickCount64();
    if (now - g.lastLog > 30000) {
        g.lastLog = now;
        LOG_INFO(std::format("{} sun ({:.3f} {:.3f} {:.3f}) colour ({:.2f} {:.2f} {:.2f}) night {:.2f}, {} openings, camera ({:.1f} {:.1f} {:.1f}), target {}x{}", kLogName, sun.dir[0],
                             sun.dir[1], sun.dir[2], sun.col[0], sun.col[1], sun.col[2], sun.night, g.rowCount, c[24], c[25], c[26], bd.Width, bd.Height));
    }
}

void ReleaseShaders() {
    SafeRelease(g.ps);
    g.shaderFailed = false;
}

} // namespace

class SunRaysPatch : public ApexPatch {
  public:
    SunRaysPatch() : ApexPatch("SunRays", nullptr) {
        RegisterFloatSetting(&g.p.intensity, "intensity", SettingWidget::Slider, Params{}.intensity, 0.0f, 2.0f,
                             "Sun patch brightness. 1 = the sun's own light; the patch colour is not changed.");
        RegisterFloatSetting(&g.p.reach, "reach", SettingWidget::Slider, Params{}.reach, 1.0f, 20.0f,
                             "How far behind a window the patch can land, in metres. Until walls block the sun, a longer reach can light the far side of the house.");
        RegisterEnumSetting(&g.p.source, "source", Params{}.source, "Where the windows' shapes come from: the glass panes the game lights through, or the wall openings", {"Glass panes", "Wall openings"});
        RegisterEnumSetting(&g.p.debug, "debug", 0, "Developer check: paint the patch or the window shapes in magenta", {"Off", "Patch", "Window shapes", "World grid", "Window columns"});
        RegisterFloatSetting(&g.p.softEdge, "softEdge", SettingWidget::Slider, Params{}.softEdge, 0.01f, 0.3f, "Softness of the patch's border, in metres");
    }

    bool Install() override {
        if (isEnabled) return true;
        lastError.clear();
        if (!GameAddr::Have({GameAddr::Id::RootPtr})) return Fail("The game's light manager was not found on this game version");
        DepthShare::Request(true); // keeps the INTZ depth swap running even with Depth Blur off
        PostScene::WantCamera(true);
        PostScene::Add(PostScene::kSunRays, SunRaysEffect);
        g.lotGen = 0;
        g.rowCount = 0;
        g.status = "Waiting for the game...";
        isEnabled = true;
        LOG_INFO(std::string(kLogName) + " Installed");
        return true;
    }

    bool Uninstall() override {
        if (!isEnabled) return true;
        lastError.clear();
        PostScene::Remove(SunRaysEffect);
        PostScene::WantCamera(false);
        DepthShare::Request(false);
        ReleaseShaders();
        g.status = "Off";
        isEnabled = false;
        LOG_INFO(std::string(kLogName) + " Uninstalled");
        return true;
    }

    // Settings are read live every frame; reinstalling would tear down the depth swap from the wrong thread
    void Update() override { pendingReinstall = false; }
};

APEX_REGISTER_FEATURE(SunRaysPatch, {.displayName = "Sun Rays",
                                     .description = "Sunlight through windows and glass doors lands on floors, objects and Sims as clear patches. "
                                                    "Part of " APEX_PRODUCT_NAME ". Credits: @loinyx",
                                     .category = "Graphics",
                                     .experimental = true,
                                     .enabledByDefault = false,
                                     .supportedVersions = VERSION_STEAM,
                                     .technicalDetails = {"Openings from the occluder lot of Real-time outdoor lamps; sun direction and colour from the game's sky object.",
                                                          "One post-scene pass reads the shared scene depth and multiplies the picture by (1 + patch).",
                                                          "Phase 2 has no roof, wall or furniture test and keeps the game's window glow."}});
