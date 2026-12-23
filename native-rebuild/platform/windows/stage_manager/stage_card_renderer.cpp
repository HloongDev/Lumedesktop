#include "platform/windows/stage_manager/stage_card_renderer.h"

#include <d3d11.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

namespace lume::platform::windows::stage_manager {
namespace {

using Microsoft::WRL::ComPtr;

constexpr float Pi = 3.14159265358979323846f;
constexpr float BaseFocalDip = 640.0f;
constexpr float ShadowPadDip = 52.0f;
constexpr std::size_t MaxGpuTextures = 12;

constexpr char kBlitShaderSource[] = R"(
cbuffer BlitParams : register(b0) {
    float4 uvRect; // (u0, v0, uScale, vScale)
};
struct BlitVSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};
BlitVSOut BlitVSMain(uint id : SV_VertexID) {
    float2 t = float2((id & 1u) ? 1.0 : 0.0, (id & 2u) ? 1.0 : 0.0);
    BlitVSOut o;
    o.pos = float4(t.x * 2.0 - 1.0, 1.0 - t.y * 2.0, 0.5, 1.0);
    o.uv = uvRect.xy + t * uvRect.zw;
    return o;
}
Texture2D srcTex : register(t0);
SamplerState linSampler : register(s0);
float4 BlitPSMain(BlitVSOut input) : SV_TARGET {
    float4 c = srcTex.Sample(linSampler, input.uv);
    return float4(c.rgb, 1.0);
}
)";

constexpr char kShaderSource[] = R"(
cbuffer CardParams : register(b0) {
    float2 viewportSize;
    float2 cardCenter;
    float2 halfSize;
    float cornerRadius;
    float focalLength;

    float4 rotRow0; // (r00, r01, r02, zOffset)
    float4 rotRow1; // (r10, r11, r12, padPx)
    float4 rotRow2; // (r20, r21, r22, scale)

    float opacity;
    float hover;
    float dim;
    float hasTexture;

    float dpiScale;
    float shadowDirX;
    float pad0;
    float pad1;
};

struct VSOut {
    float4 pos : SV_POSITION;
    float2 localPx : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID) {
    float2 corner = float2((id & 1u) ? 1.0 : -1.0, (id & 2u) ? 1.0 : -1.0);
    float pad = rotRow1.w;
    float2 local = corner * (halfSize + pad);

    float scale = rotRow2.w;
    float3 p = float3(local.x * scale, local.y * scale, 0.0);
    float3 r;
    r.x = dot(rotRow0.xyz, p);
    r.y = dot(rotRow1.xyz, p);
    r.z = dot(rotRow2.xyz, p) + rotRow0.w;

    float invPersp = max(60.0, focalLength + r.z) / focalLength;
    float persp = 1.0 / invPersp;
    float2 screenPx = cardCenter + r.xy * persp;

    VSOut o;
    float2 ndc = float2(
        (screenPx.x / viewportSize.x) * 2.0 - 1.0,
        1.0 - (screenPx.y / viewportSize.y) * 2.0);
    // Multiply NDC by invPersp (= w) so D3D11 performs true hardware perspective-correct
    // interpolation of localPx, UVs, and anisotropic mip gradients without a diagonal kink.
    o.pos = float4(ndc * invPersp, 0.5 * invPersp, invPersp);
    o.localPx = local;
    return o;
}

Texture2D windowTex : register(t0);
SamplerState anisoSampler : register(s0);

float sdRoundedBox(float2 p, float2 b, float r) {
    float2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float4 PSMain(VSOut input) : SV_TARGET {
    float2 p = input.localPx;
    float2 b = halfSize;
    float r = min(cornerRadius, min(b.x, b.y));

    float d = sdRoundedBox(p, b, r);
    float aa = max(fwidth(d), 0.75);

    // 1) Soft multi-layer macOS ambient + elevated drop shadow behind the card
    float padPx = rotRow1.w;
    float lift = lerp(1.0, 1.42, hover);
    float2 shadowShift = float2(shadowDirX * (3.5 + 3.0 * hover), 9.0 + 6.0 * hover) * dpiScale;
    float dSoft = sdRoundedBox(p - shadowShift, b, r);
    float softBlur = (15.0 * lift) * dpiScale;
    float edgeDist = max(abs(p.x) - b.x, abs(p.y) - b.y);
    float padFade = 1.0 - smoothstep(padPx * 0.55, padPx * 0.98, edgeDist);
    float softShadow = exp(-max(dSoft, 0.0) / max(1.0, softBlur)) * lerp(0.36, 0.45, hover) * padFade;

    float2 tightShift = float2(shadowDirX * 1.2, 3.0 + 2.0 * hover) * dpiScale;
    float dTight = sdRoundedBox(p - tightShift, b, r);
    float tightBlur = (4.0 * lift) * dpiScale;
    float tightShadow = exp(-max(dTight, 0.0) / max(1.0, tightBlur)) * lerp(0.30, 0.36, hover) * padFade;

    float shadowA = saturate(softShadow + tightShadow * (1.0 - softShadow)) * opacity;
    float4 outCol = float4(0.0, 0.0, 0.0, shadowA);

    // 2) Card interior with crisp analytical AA rounded corners
    float cardMask = 1.0 - smoothstep(-aa * 0.65, aa * 0.65, d);
    if (cardMask > 0.001) {
        float2 uv = (p + b) / (2.0 * b);
        float3 cardRgb;
        if (hasTexture > 0.5) {
            float4 sampled = windowTex.Sample(anisoSampler, uv);
            cardRgb = sampled.rgb;
        } else {
            // Elegant dark frosted macOS placeholder gradient while waiting for snapshot
            float grad = saturate(1.0 - uv.y * 0.45 - uv.x * 0.15);
            cardRgb = lerp(float3(0.11, 0.13, 0.17), float3(0.22, 0.25, 0.32), grad);
        }

        // Subtle directional sheen across the tilted card plane to accentuate 3D depth
        // (outer closer edge slightly brighter, receding inner edge subtly deeper)
        float uvDepthX = shadowDirX >= 0.0 ? uv.x : (1.0 - uv.x);
        float sheen = lerp(1.045, 0.935, saturate(uvDepthX * 0.72 + uv.y * 0.28));
        cardRgb *= lerp(sheen, 1.0, hover * 0.65) * dim;

        // Subtle macOS specular top glaze + glass inner rim border
        float topGlaze = pow(saturate(1.0 - uv.y * 2.4), 2.2) * lerp(0.035, 0.085, hover);
        cardRgb = saturate(cardRgb + topGlaze);

        float borderWidth = 1.2 * dpiScale;
        float innerRim = smoothstep(-borderWidth - aa, -borderWidth * 0.35, d) *
                         (1.0 - smoothstep(-aa * 0.5, aa * 0.5, d));
        float rimDirectional = lerp(1.18, 0.55, saturate(uvDepthX * 0.55 + uv.y * 0.45));
        float rimStrength = lerp(0.28, 0.62, hover) * rimDirectional;
        cardRgb = lerp(cardRgb, float3(1.0, 1.0, 1.0), saturate(innerRim * rimStrength));

        // Subtle 1px dark outer hairline for separation on bright wallpapers
        float outerLine = smoothstep(-aa * 0.8, 0.0, d) * (1.0 - smoothstep(0.0, aa * 1.1, d));
        cardRgb = lerp(cardRgb, float3(0.03, 0.04, 0.07), outerLine * 0.38);

        float cardA = cardMask * opacity;
        float4 cardPremul = float4(cardRgb * cardA, cardA);
        // Premultiplied alpha composite: card over shadow
        outCol = cardPremul + outCol * (1.0 - cardA);
    }

    return outCol;
}
)";

struct alignas(16) CardConstantBuffer {
    float viewportSize[2];
    float cardCenter[2];
    float halfSize[2];
    float cornerRadius;
    float focalLength;

    float rotRow0[4];
    float rotRow1[4];
    float rotRow2[4];

    float opacity;
    float hover;
    float dim;
    float hasTexture;

    float dpiScale;
    float shadowDirX;
    float pad0;
    float pad1;
};

void BuildRotationRows(float tiltYDeg, float tiltXDeg,
                       float (&row0)[3], float (&row1)[3], float (&row2)[3]) noexcept {
    // Screen space: +X right, +Y down, +Z into screen (away from viewer).
    // Positive tiltYDeg brings left edge closer (-Z, taller) and recedes right edge (+Z, shorter),
    // matching macOS Stage Manager docked on the left edge. Negative mirrors for the right edge.
    const float ry = tiltYDeg * (Pi / 180.0f);
    const float rx = tiltXDeg * (Pi / 180.0f);
    const float cy = std::cos(ry), sy = std::sin(ry);
    const float cx = std::cos(rx), sx = std::sin(rx);
    // R = Rx(rx) * Ry(ry)
    row0[0] = cy;
    row0[1] = 0.0f;
    row0[2] = -sy;

    row1[0] = -sx * sy;
    row1[1] = cx;
    row1[2] = -sx * cy;

    row2[0] = cx * sy;
    row2[1] = sx;
    row2[2] = cx * cy;
}

}  // namespace

ProjectedQuad ProjectCardQuad(const PerspectiveCardDraw& card, float, float, float dpiScale) {
    float r0[3]{}, r1[3]{}, r2[3]{};
    BuildRotationRows(card.tiltYDeg, card.tiltXDeg, r0, r1, r2);
    const float focal = BaseFocalDip * dpiScale;
    const float hw = card.width * 0.5f * card.scale;
    const float hh = card.height * 0.5f * card.scale;
    // TL, TR, BR, BL
    constexpr float sx[4] = {-1.0f, 1.0f, 1.0f, -1.0f};
    constexpr float sy[4] = {-1.0f, -1.0f, 1.0f, 1.0f};
    ProjectedQuad quad{};
    for (int i = 0; i < 4; ++i) {
        const float lx = sx[i] * hw;
        const float ly = sy[i] * hh;
        const float rx = r0[0] * lx + r0[1] * ly;
        const float ry = r1[0] * lx + r1[1] * ly;
        const float rz = r2[0] * lx + r2[1] * ly + card.zOffset;
        const float persp = focal / std::max(60.0f, focal + rz);
        quad.x[static_cast<std::size_t>(i)] = card.centerX + rx * persp;
        quad.y[static_cast<std::size_t>(i)] = card.centerY + ry * persp;
    }
    return quad;
}

bool PointInProjectedQuad(float px, float py, const ProjectedQuad& quad) noexcept {
    bool hasNeg = false, hasPos = false;
    for (std::size_t i = 0; i < 4; ++i) {
        const std::size_t j = (i + 1) & 3u;
        const float cross = (quad.x[j] - quad.x[i]) * (py - quad.y[i]) -
                            (quad.y[j] - quad.y[i]) * (px - quad.x[i]);
        if (cross < 0.0f) hasNeg = true;
        else if (cross > 0.0f) hasPos = true;
    }
    return !(hasNeg && hasPos);
}

struct StageCardRenderer::Impl {
    struct CachedTexture {
        std::uint64_t generation = 0;
        unsigned width = 0;
        unsigned height = 0;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> srv;
    };

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> cbuffer;
    ComPtr<ID3D11VertexShader> blitVs;
    ComPtr<ID3D11PixelShader> blitPs;
    ComPtr<ID3D11Buffer> blitCbuffer;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11SamplerState> linearSampler;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11RasterizerState> rasterizer;

    unsigned rtWidth = 0;
    unsigned rtHeight = 0;
    ComPtr<ID3D11Texture2D> rtTex;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11Texture2D> stagingTex;

    std::map<std::uint64_t, CachedTexture> textures;
    std::uint64_t deviceGeneration = 0;
    ULONGLONG retryAfterMs = 0;
    bool initialized = false;
    bool failed = false;

    bool IsDeviceRemoved() const noexcept {
        return device && FAILED(device->GetDeviceRemovedReason());
    }

    bool EnsureInitialized() {
        if (initialized) {
            if (!IsDeviceRemoved()) return true;
            Release();
        }
        if (failed) {
            if (GetTickCount64() < retryAfterMs) return false;
            failed = false;
        }

        auto markInitFailed = [&]() -> bool {
            Release();
            failed = true;
            retryAfterMs = GetTickCount64() + 1500;
            return false;
        };

        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL chosen{};
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                       levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                                       &device, &chosen, &context);
        if (FAILED(hr)) {
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                                   levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                                   &device, &chosen, &context);
        }
        if (FAILED(hr) || !device || !context) return markInitFailed();

        // Enable D3D11 multithread protection because WgcLiveCapture shares this device
        // with Windows.Graphics.Capture's free-threaded frame pool.
        ComPtr<ID3D11Multithread> multithread;
        if (SUCCEEDED(device.As(&multithread)) && multithread) {
            multithread->SetMultithreadProtected(TRUE);
        }

        ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;
        hr = D3DCompile(kShaderSource, sizeof(kShaderSource) - 1, nullptr, nullptr, nullptr,
                        "VSMain", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsBlob, &errBlob);
        if (FAILED(hr)) return markInitFailed();
        hr = D3DCompile(kShaderSource, sizeof(kShaderSource) - 1, nullptr, nullptr, nullptr,
                        "PSMain", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psBlob, &errBlob);
        if (FAILED(hr)) return markInitFailed();

        if (FAILED(device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs)) ||
            FAILED(device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps))) {
            return markInitFailed();
        }

        ComPtr<ID3DBlob> bVsBlob, bPsBlob;
        if (SUCCEEDED(D3DCompile(kBlitShaderSource, sizeof(kBlitShaderSource) - 1, nullptr, nullptr, nullptr,
                                 "BlitVSMain", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &bVsBlob, &errBlob)) &&
            SUCCEEDED(D3DCompile(kBlitShaderSource, sizeof(kBlitShaderSource) - 1, nullptr, nullptr, nullptr,
                                 "BlitPSMain", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &bPsBlob, &errBlob))) {
            device->CreateVertexShader(bVsBlob->GetBufferPointer(), bVsBlob->GetBufferSize(), nullptr, &blitVs);
            device->CreatePixelShader(bPsBlob->GetBufferPointer(), bPsBlob->GetBufferSize(), nullptr, &blitPs);
        }

        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.ByteWidth = sizeof(CardConstantBuffer);
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&cbDesc, nullptr, &cbuffer))) return markInitFailed();

        D3D11_BUFFER_DESC blitCbDesc{};
        blitCbDesc.ByteWidth = 16;
        blitCbDesc.Usage = D3D11_USAGE_DYNAMIC;
        blitCbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        blitCbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        device->CreateBuffer(&blitCbDesc, nullptr, &blitCbuffer);

        D3D11_SAMPLER_DESC sampDesc{};
        sampDesc.Filter = D3D11_FILTER_ANISOTROPIC;
        sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.MaxAnisotropy = 16;
        sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&sampDesc, &sampler))) return markInitFailed();

        D3D11_SAMPLER_DESC linDesc = sampDesc;
        linDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        linDesc.MaxAnisotropy = 1;
        device->CreateSamplerState(&linDesc, &linearSampler);

        D3D11_BLEND_DESC blendDesc{};
        blendDesc.RenderTarget[0].BlendEnable = TRUE;
        blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&blendDesc, &blend))) return markInitFailed();

        D3D11_RASTERIZER_DESC rastDesc{};
        rastDesc.FillMode = D3D11_FILL_SOLID;
        rastDesc.CullMode = D3D11_CULL_NONE;
        rastDesc.DepthClipEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&rastDesc, &rasterizer))) return markInitFailed();

        ++deviceGeneration;
        initialized = true;
        return true;
    }

    bool EnsureRenderTarget(unsigned w, unsigned h) {
        if (rtTex && stagingTex && rtWidth == w && rtHeight == h) return true;
        rtv.Reset();
        rtTex.Reset();
        stagingTex.Reset();
        rtWidth = rtHeight = 0;

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &rtTex))) return false;
        if (FAILED(device->CreateRenderTargetView(rtTex.Get(), nullptr, &rtv))) return false;

        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &stagingTex))) return false;

        rtWidth = w;
        rtHeight = h;
        return true;
    }

    ID3D11ShaderResourceView* GetOrUploadTexture(std::uint64_t key, const WindowSnapshot* snap) {
        if (!snap || snap->width == 0 || snap->height == 0 ||
            snap->pixels.size() < static_cast<std::size_t>(snap->width) * static_cast<std::size_t>(snap->height)) {
            return nullptr;
        }
        auto& entry = textures[key];
        if (entry.srv && entry.generation == snap->generation &&
            entry.width == snap->width && entry.height == snap->height) {
            return entry.srv.Get();
        }
        if (textures.size() > MaxGpuTextures) {
            for (auto it = textures.begin(); it != textures.end();) {
                if (it->first != key) { it = textures.erase(it); break; }
                ++it;
            }
        }
        if (!entry.texture || entry.width != snap->width || entry.height != snap->height) {
            entry.srv.Reset();
            entry.texture.Reset();
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = snap->width;
            desc.Height = snap->height;
            desc.MipLevels = 0;  // full mip chain for crisp 3D perspective filtering
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &entry.texture))) return nullptr;

            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = desc.Format;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MostDetailedMip = 0;
            srvDesc.Texture2D.MipLevels = static_cast<UINT>(-1);
            if (FAILED(device->CreateShaderResourceView(entry.texture.Get(), &srvDesc, &entry.srv))) {
                entry.texture.Reset();
                return nullptr;
            }
            entry.width = snap->width;
            entry.height = snap->height;
        }
        context->UpdateSubresource(entry.texture.Get(), 0, nullptr,
                                   snap->pixels.data(), snap->width * 4u, 0);
        context->GenerateMips(entry.srv.Get());
        entry.generation = snap->generation;
        return entry.srv.Get();
    }

    bool RenderOnce(unsigned pixelWidth, unsigned pixelHeight, float dpiScale,
                    const std::vector<PerspectiveCardDraw>& cards, bool allowLiveSrv,
                    WidgetBitmap& output) {
        if (pixelWidth == 0 || pixelHeight == 0) return false;
        if (!EnsureInitialized() || !EnsureRenderTarget(pixelWidth, pixelHeight)) return false;

        const float clearColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        ID3D11RenderTargetView* rtvPtr = rtv.Get();
        context->OMSetRenderTargets(1, &rtvPtr, nullptr);
        context->ClearRenderTargetView(rtvPtr, clearColor);

        D3D11_VIEWPORT vp{};
        vp.Width = static_cast<float>(pixelWidth);
        vp.Height = static_cast<float>(pixelHeight);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        context->RSSetViewports(1, &vp);
        context->RSSetState(rasterizer.Get());

        const float blendFactor[4] = {0, 0, 0, 0};
        context->OMSetBlendState(blend.Get(), blendFactor, 0xffffffffu);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);

        ID3D11Buffer* cbPtr = cbuffer.Get();
        context->VSSetConstantBuffers(0, 1, &cbPtr);
        context->PSSetConstantBuffers(0, 1, &cbPtr);
        ID3D11SamplerState* sampPtr = sampler.Get();
        context->PSSetSamplers(0, 1, &sampPtr);

        const float focal = BaseFocalDip * dpiScale;
        const float padPx = ShadowPadDip * dpiScale;
        std::set<std::uint64_t> usedSnapshotKeys;

        for (const auto& card : cards) {
            if (card.opacity <= 0.002f || card.width <= 1.0f || card.height <= 1.0f) continue;

            ID3D11ShaderResourceView* liveSrv = allowLiveSrv ? card.liveSrv : nullptr;
            if (!liveSrv && card.snapshot) usedSnapshotKeys.insert(card.textureKey);
            ID3D11ShaderResourceView* srv = liveSrv
                ? liveSrv
                : GetOrUploadTexture(card.textureKey, card.snapshot.get());
            context->PSSetShaderResources(0, 1, &srv);

            float r0[3]{}, r1[3]{}, r2[3]{};
            BuildRotationRows(card.tiltYDeg, card.tiltXDeg, r0, r1, r2);

            CardConstantBuffer cb{};
            cb.viewportSize[0] = static_cast<float>(pixelWidth);
            cb.viewportSize[1] = static_cast<float>(pixelHeight);
            cb.cardCenter[0] = card.centerX;
            cb.cardCenter[1] = card.centerY;
            cb.halfSize[0] = card.width * 0.5f;
            cb.halfSize[1] = card.height * 0.5f;
            cb.cornerRadius = card.cornerRadius;
            cb.focalLength = focal;

            cb.rotRow0[0] = r0[0]; cb.rotRow0[1] = r0[1]; cb.rotRow0[2] = r0[2]; cb.rotRow0[3] = card.zOffset;
            cb.rotRow1[0] = r1[0]; cb.rotRow1[1] = r1[1]; cb.rotRow1[2] = r1[2]; cb.rotRow1[3] = padPx;
            cb.rotRow2[0] = r2[0]; cb.rotRow2[1] = r2[1]; cb.rotRow2[2] = r2[2]; cb.rotRow2[3] = card.scale;

            cb.opacity = std::clamp(card.opacity, 0.0f, 1.0f);
            cb.hover = std::clamp(card.hover, 0.0f, 1.0f);
            cb.dim = card.dim;
            cb.hasTexture = srv ? 1.0f : 0.0f;
            cb.dpiScale = dpiScale;
            cb.shadowDirX = card.tiltYDeg >= 0.0f ? 1.0f : -1.0f;

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(cbuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                ID3D11ShaderResourceView* nullSrv = nullptr;
                context->PSSetShaderResources(0, 1, &nullSrv);
                return false;
            }
            std::memcpy(mapped.pData, &cb, sizeof(cb));
            context->Unmap(cbuffer.Get(), 0);
            context->Draw(4, 0);
        }

        ID3D11ShaderResourceView* nullSrv = nullptr;
        context->PSSetShaderResources(0, 1, &nullSrv);
        context->CopyResource(stagingTex.Get(), rtTex.Get());

        D3D11_MAPPED_SUBRESOURCE readMap{};
        if (FAILED(context->Map(stagingTex.Get(), 0, D3D11_MAP_READ, 0, &readMap))) return false;
        output.width = pixelWidth;
        output.height = pixelHeight;
        output.pixels.resize(static_cast<std::size_t>(pixelWidth) * static_cast<std::size_t>(pixelHeight));
        const auto* srcBytes = static_cast<const std::uint8_t*>(readMap.pData);
        const std::size_t rowBytes = static_cast<std::size_t>(pixelWidth) * 4u;
        for (unsigned row = 0; row < pixelHeight; ++row) {
            std::memcpy(output.pixels.data() + static_cast<std::size_t>(row) * pixelWidth,
                        srcBytes + static_cast<std::size_t>(row) * readMap.RowPitch,
                        rowBytes);
        }
        context->Unmap(stagingTex.Get(), 0);

        // Prune stale snapshot GPU textures not used in this frame once over the soft budget.
        if (textures.size() > MaxGpuTextures) {
            for (auto it = textures.begin(); it != textures.end();) {
                if (!usedSnapshotKeys.count(it->first)) it = textures.erase(it);
                else ++it;
            }
        }
        return true;
    }

    bool Render(unsigned pixelWidth, unsigned pixelHeight, float dpiScale,
                const std::vector<PerspectiveCardDraw>& cards, WidgetBitmap& output) {
        if (pixelWidth == 0 || pixelHeight == 0) return false;
        // If the GPU driver was updated or reset (DXGI_ERROR_DEVICE_REMOVED/RESET),
        // recreate the D3D11 device before drawing and skip stale live SRVs from the old device.
        const bool lostBeforeDraw = initialized && IsDeviceRemoved();
        if (lostBeforeDraw) {
            Release();
        }
        if (RenderOnce(pixelWidth, pixelHeight, dpiScale, cards, !lostBeforeDraw, output)) {
            return true;
        }
        if (IsDeviceRemoved()) {
            Release();
            return RenderOnce(pixelWidth, pixelHeight, dpiScale, cards, false, output);
        }
        return false;
    }

    bool DownsampleTexture(ID3D11Texture2D* srcTex,
                           unsigned srcX, unsigned srcY, unsigned srcW, unsigned srcH,
                           unsigned dstW, unsigned dstH,
                           ID3D11RenderTargetView* dstRtv) {
        if (!EnsureInitialized() || IsDeviceRemoved() || !srcTex || !dstRtv ||
            !blitVs || !blitPs || !blitCbuffer || !linearSampler ||
            srcW == 0 || srcH == 0 || dstW == 0 || dstH == 0) {
            return false;
        }
        D3D11_TEXTURE2D_DESC srcDesc{};
        srcTex->GetDesc(&srcDesc);
        if (!(srcDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE) || srcDesc.Width == 0 || srcDesc.Height == 0) {
            return false;
        }
        ComPtr<ID3D11ShaderResourceView> srcSrv;
        if (FAILED(device->CreateShaderResourceView(srcTex, nullptr, &srcSrv)) || !srcSrv) {
            return false;
        }

        const float uvRect[4] = {
            static_cast<float>(srcX) / static_cast<float>(srcDesc.Width),
            static_cast<float>(srcY) / static_cast<float>(srcDesc.Height),
            static_cast<float>(srcW) / static_cast<float>(srcDesc.Width),
            static_cast<float>(srcH) / static_cast<float>(srcDesc.Height),
        };
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(blitCbuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            return false;
        }
        std::memcpy(mapped.pData, uvRect, sizeof(uvRect));
        context->Unmap(blitCbuffer.Get(), 0);

        context->OMSetRenderTargets(1, &dstRtv, nullptr);
        D3D11_VIEWPORT vp{};
        vp.Width = static_cast<float>(dstW);
        vp.Height = static_cast<float>(dstH);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        context->RSSetViewports(1, &vp);
        context->RSSetState(rasterizer.Get());
        context->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->VSSetShader(blitVs.Get(), nullptr, 0);
        context->PSSetShader(blitPs.Get(), nullptr, 0);
        ID3D11Buffer* cbPtr = blitCbuffer.Get();
        context->VSSetConstantBuffers(0, 1, &cbPtr);
        ID3D11SamplerState* sampPtr = linearSampler.Get();
        context->PSSetSamplers(0, 1, &sampPtr);
        ID3D11ShaderResourceView* srvPtr = srcSrv.Get();
        context->PSSetShaderResources(0, 1, &srvPtr);
        context->Draw(4, 0);

        ID3D11ShaderResourceView* nullSrv = nullptr;
        context->PSSetShaderResources(0, 1, &nullSrv);
        ID3D11RenderTargetView* nullRtv = nullptr;
        context->OMSetRenderTargets(1, &nullRtv, nullptr);
        return true;
    }

    void TrimDevice() noexcept {
        if (!device) return;
        if (context) {
            context->ClearState();
            context->Flush();
        }
        ComPtr<IDXGIDevice3> dxgi3;
        if (SUCCEEDED(device.As(&dxgi3)) && dxgi3) {
            dxgi3->Trim();
        }
    }

    void ReleaseTransientSurfaces() {
        textures.clear();
        rtv.Reset();
        rtTex.Reset();
        stagingTex.Reset();
        rtWidth = rtHeight = 0;
        TrimDevice();
    }

    void Release() {
        textures.clear();
        rtv.Reset();
        rtTex.Reset();
        stagingTex.Reset();
        rasterizer.Reset();
        blend.Reset();
        linearSampler.Reset();
        sampler.Reset();
        blitCbuffer.Reset();
        blitPs.Reset();
        blitVs.Reset();
        cbuffer.Reset();
        ps.Reset();
        vs.Reset();
        TrimDevice();
        context.Reset();
        device.Reset();
        rtWidth = rtHeight = 0;
        initialized = false;
        failed = false;
    }
};

StageCardRenderer::StageCardRenderer() : impl_(std::make_unique<Impl>()) {}
StageCardRenderer::~StageCardRenderer() = default;

bool StageCardRenderer::Render(unsigned pixelWidth, unsigned pixelHeight, float dpiScale,
                               const std::vector<PerspectiveCardDraw>& cards, WidgetBitmap& output) {
    return impl_->Render(pixelWidth, pixelHeight, dpiScale, cards, output);
}

ID3D11Device* StageCardRenderer::EnsureDevice() {
    return impl_->EnsureInitialized() ? impl_->device.Get() : nullptr;
}

ID3D11DeviceContext* StageCardRenderer::Context() noexcept {
    return impl_->context.Get();
}

bool StageCardRenderer::IsDeviceLost() const noexcept {
    return impl_->IsDeviceRemoved();
}

std::uint64_t StageCardRenderer::DeviceGeneration() const noexcept {
    return impl_->deviceGeneration;
}

bool StageCardRenderer::DownsampleTexture(ID3D11Texture2D* srcTex,
                                          unsigned srcX, unsigned srcY, unsigned srcW, unsigned srcH,
                                          unsigned dstW, unsigned dstH,
                                          ID3D11RenderTargetView* dstRtv) {
    return impl_->DownsampleTexture(srcTex, srcX, srcY, srcW, srcH, dstW, dstH, dstRtv);
}

void StageCardRenderer::ReleaseTransientSurfaces() {
    impl_->ReleaseTransientSurfaces();
}

void StageCardRenderer::TrimDevice() noexcept {
    impl_->TrimDevice();
}

void StageCardRenderer::Release() {
    impl_->Release();
}

}  // namespace lume::platform::windows::stage_manager
