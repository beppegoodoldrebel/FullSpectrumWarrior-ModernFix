// Post-process shaders for the d3d9 proxy.
//
// kSharpenHlsl: contrast-adaptive sharpening (own implementation of the CAS idea): a negative
// lobe on the 4 neighbours whose weight shrinks where the local range is already high (edges) or
// near black/white, so flat textures get crisper without halos on strong edges.
// c0 = (1/w, 1/h, w, h), c1.x = strength 0..1.
static const char* const kSharpenHlsl = R"HLSL(
sampler2D Src : register(s0);
float4 Rcp : register(c0);
float4 Tune : register(c1);

float3 T(float2 uv) { return tex2Dlod(Src, float4(uv, 0, 0)).rgb; }

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float3 a = T(uv + float2(-Rcp.x, -Rcp.y));
    float3 b = T(uv + float2(0, -Rcp.y));
    float3 c = T(uv + float2( Rcp.x, -Rcp.y));
    float3 d = T(uv + float2(-Rcp.x, 0));
    float3 e = T(uv);
    float3 f = T(uv + float2( Rcp.x, 0));
    float3 g = T(uv + float2(-Rcp.x,  Rcp.y));
    float3 h = T(uv + float2(0,  Rcp.y));
    float3 i = T(uv + float2( Rcp.x,  Rcp.y));

    // soft min / max over the cross and the full 3x3
    float3 mnC = min(min(min(d, e), min(f, b)), h);
    float3 mxC = max(max(max(d, e), max(f, b)), h);
    float3 mn = mnC + min(mnC, min(min(a, c), min(g, i)));
    float3 mx = mxC + max(mxC, max(max(a, c), max(g, i)));

    // amount: large in low-contrast areas, small on strong edges / near 0 or 1
    float3 amp = saturate(min(mn, 2.0 - mx) / max(mx, 1e-4));
    amp = sqrt(amp);
    float peak = -1.0 / lerp(8.0, 5.0, saturate(Tune.x));
    float3 w = amp * peak;

    float3 col = (b * w + d * w + f * w + h * w + e) / (1.0 + 4.0 * w);
    return float4(saturate(col), 1);
}
)HLSL";

// FXAA-style post-process anti-aliasing for the d3d9 proxy (ps_3_0, compiled at run time with
// the system d3dcompiler_47.dll). Own implementation of the usual algorithm: local luma contrast
// test, edge orientation, search along the edge for its ends, blend across the edge plus a
// sub-pixel term.
#pragma once

static const char* const kFxaaHlsl = R"HLSL(
sampler2D Src : register(s0);
float4 Rcp : register(c0);    // xy = 1 / size
float4 Tune : register(c1);   // x = sub-pixel amount, y = edge threshold, z = min threshold

float L(float2 uv) { return dot(tex2Dlod(Src, float4(uv, 0, 0)).rgb, float3(0.299, 0.587, 0.114)); }

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float4 cM = tex2Dlod(Src, float4(uv, 0, 0));
    float lM = dot(cM.rgb, float3(0.299, 0.587, 0.114));
    float lN = L(uv + float2(0, -Rcp.y));
    float lS = L(uv + float2(0,  Rcp.y));
    float lW = L(uv + float2(-Rcp.x, 0));
    float lE = L(uv + float2( Rcp.x, 0));
    float lMax = max(lM, max(max(lN, lS), max(lW, lE)));
    float lMin = min(lM, min(min(lN, lS), min(lW, lE)));
    float range = lMax - lMin;
    if (range < max(Tune.z, lMax * Tune.y))
        return float4(cM.rgb, 1);

    float lNW = L(uv + float2(-Rcp.x, -Rcp.y));
    float lNE = L(uv + float2( Rcp.x, -Rcp.y));
    float lSW = L(uv + float2(-Rcp.x,  Rcp.y));
    float lSE = L(uv + float2( Rcp.x,  Rcp.y));

    // sub-pixel aliasing amount
    float lAvg = (2.0 * (lN + lS + lW + lE) + lNW + lNE + lSW + lSE) / 12.0;
    float sub = saturate(abs(lAvg - lM) / range);
    sub = smoothstep(0, 1, sub);
    sub = sub * sub * Tune.x;

    // orientation
    float edgeH = abs(lNW + lNE - 2 * lN) + 2 * abs(lW + lE - 2 * lM) + abs(lSW + lSE - 2 * lS);
    float edgeV = abs(lNW + lSW - 2 * lW) + 2 * abs(lN + lS - 2 * lM) + abs(lNE + lSE - 2 * lE);
    bool horz = edgeH >= edgeV;

    float stepLen = horz ? Rcp.y : Rcp.x;
    float lNeg = horz ? lN : lW;
    float lPos = horz ? lS : lE;
    float gNeg = abs(lNeg - lM);
    float gPos = abs(lPos - lM);
    float lOpp = lPos;
    float grad = gPos;
    if (gNeg >= gPos) { stepLen = -stepLen; lOpp = lNeg; grad = gNeg; }

    float2 uvE = uv;
    if (horz) uvE.y += stepLen * 0.5; else uvE.x += stepLen * 0.5;
    float2 dir = horz ? float2(Rcp.x, 0) : float2(0, Rcp.y);
    float lEdge = 0.5 * (lM + lOpp);
    float gScaled = 0.25 * grad;

    float2 p1 = uvE - dir;
    float2 p2 = uvE + dir;
    float e1 = L(p1) - lEdge;
    float e2 = L(p2) - lEdge;
    bool d1 = abs(e1) >= gScaled;
    bool d2 = abs(e2) >= gScaled;
    const float steps[10] = { 1, 1, 1, 1, 1.5, 2, 2, 2, 4, 8 };
    [unroll] for (int i = 0; i < 10; i++) {
        if (!d1) { p1 -= dir * steps[i]; e1 = L(p1) - lEdge; d1 = abs(e1) >= gScaled; }
        if (!d2) { p2 += dir * steps[i]; e2 = L(p2) - lEdge; d2 = abs(e2) >= gScaled; }
    }

    float dist1 = horz ? (uv.x - p1.x) : (uv.y - p1.y);
    float dist2 = horz ? (p2.x - uv.x) : (p2.y - uv.y);
    bool closer1 = dist1 < dist2;
    float dist = min(dist1, dist2);
    float pixOff = 0.5 - dist / (dist1 + dist2);
    bool mLower = lM < lEdge;
    bool good = ((closer1 ? e1 : e2) < 0) != mLower;
    float off = max(good ? pixOff : 0, sub);

    float2 uvF = uv;
    if (horz) uvF.y += off * stepLen; else uvF.x += off * stepLen;
    return float4(tex2Dlod(Src, float4(uvF, 0, 0)).rgb, 1);
}
)HLSL";
