Texture2D gCurrentColor : register(t0);
Texture2D gHistoryColor : register(t1);
Texture2D<float2> gVelocityMap : register(t2);
Texture2D<float> gDepthMap : register(t3);

SamplerState gsamPointClamp : register(s0);
SamplerState gsamLinearClamp : register(s1);

cbuffer cbPass : register(b0)
{
    float4x4 gView;
    float4x4 gInvView;
    float4x4 gProj;
    float4x4 gInvProj;
    float4x4 gViewProj;
    float4x4 gInvViewProj;
    float3 gEyePosW;
    float cbPerObjectPad1;
    float2 gRenderTargetSize;
    float2 gInvRenderTargetSize;
    float gNearZ;
    float gFarZ;
    float gTotalTime;
    float gDeltaTime;

    float4 gAmbientLight;
    float4 gLightsPad[48];

    float4x4 gLightViewProj[4];
    float4 gCascadeSplits;

    float gGamma;
    float3 gGammaPad;

    int gEdgeDetection;
    int gVCRFilter;
    int gNumActiveSpotLights;
    int gPostFXPad;

    int gUseBeckmann;
    int3 gUseBeckmannPad;

    float4x4 gUnjitteredViewProj;
    float4x4 gPrevUnjitteredViewProj;
    float3 gPrevEyePosW;
    float gPrevTotalTime;
    float2 gJitterUV;
    float2 gPrevJitterUV;

    float gTAABlendFactor;
    int gTAAFirstFrame;
    int gTAAEnableReprojection;
    int gTAAEnableClamping;

    int gTAAEnabled;
    int gVisualizeMotionVectors;
    int gTAAClampMode;
    int gTAAPad;
};

struct VertexOut
{
    float4 PosH : SV_POSITION;
    float2 TexC : TEXCOORD0;
};

VertexOut VS(uint vertID : SV_VertexID)
{
    float2 uv = float2((vertID << 1) & 2, vertID & 2);
    VertexOut o;
    o.PosH = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    o.TexC = uv;
    return o;
}

float LumaYCoCg(float3 rgb)
{
    return dot(rgb, float3(0.25f, 0.50f, 0.25f));
}

float3 ToneCompress(float3 rgb)
{
    return rgb / (1.0f + max(0.0f, LumaYCoCg(rgb)));
}

float3 ToneUncompress(float3 rgb)
{
    float l = min(LumaYCoCg(rgb), 0.9999f);
    return rgb / (1.0f - l);
}

float3 RGBToYCoCg(float3 rgb)
{
    float Y = 0.25f * rgb.r + 0.50f * rgb.g + 0.25f * rgb.b;
    float Co = 0.50f * rgb.r - 0.50f * rgb.b;
    float Cg = -0.25f * rgb.r + 0.50f * rgb.g - 0.25f * rgb.b;
    return float3(Y, Co, Cg);
}

float3 YCoCgToRGB(float3 ycocg)
{
    float tmp = ycocg.x - ycocg.z;
    float r = tmp + ycocg.y;
    float g = ycocg.x + ycocg.z;
    float b = tmp - ycocg.y;
    return max(0.0f, float3(r, g, b));
}

float3 ClipAABB(float3 aabbMin, float3 aabbMax, float3 historySample)
{
    float3 pClip = 0.5f * (aabbMax + aabbMin);
    float3 eClip = 0.5f * (aabbMax - aabbMin) + 1e-6f;

    float3 vClip = historySample - pClip;
    float3 vUnit = vClip / eClip;
    float3 aUnit = abs(vUnit);
    float maUnit = max(aUnit.x, max(aUnit.y, aUnit.z));

    if (maUnit > 1.0f)
        return pClip + vClip / maUnit;
    else
        return historySample;
}

float3 SampleHistoryCatmullRom(float2 uv, float2 texSize)
{
    float2 samplePos = uv * texSize;
    float2 texPos1 = floor(samplePos - 0.5f) + 0.5f;
    float2 f = samplePos - texPos1;

    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
    float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
    float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
    float2 w3 = f * f * (-0.5f + 0.5f * f);

    float2 w12 = w1 + w2;
    float2 offset12 = w2 / max(w12, 1e-5f);

    float2 texPos0 = (texPos1 - 1.0f) / texSize;
    float2 texPos3 = (texPos1 + 2.0f) / texSize;
    float2 texPos12 = (texPos1 + offset12) / texSize;

    float3 result = 0.0f;
    result += gHistoryColor.SampleLevel(gsamLinearClamp, float2(texPos12.x, texPos0.y), 0).rgb * (w12.x * w0.y);
    result += gHistoryColor.SampleLevel(gsamLinearClamp, float2(texPos0.x, texPos12.y), 0).rgb * (w0.x * w12.y);
    result += gHistoryColor.SampleLevel(gsamLinearClamp, float2(texPos12.x, texPos12.y), 0).rgb * (w12.x * w12.y);
    result += gHistoryColor.SampleLevel(gsamLinearClamp, float2(texPos3.x, texPos12.y), 0).rgb * (w3.x * w12.y);
    result += gHistoryColor.SampleLevel(gsamLinearClamp, float2(texPos12.x, texPos3.y), 0).rgb * (w12.x * w3.y);

    float totalWeight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(0.0f, result / max(totalWeight, 1e-5f));
}

float4 PS(VertexOut pin) : SV_Target
{
    int2 texSize = int2(gRenderTargetSize);
    int2 pixelCoord = clamp(int2(pin.PosH.xy), int2(0, 0), texSize - int2(1, 1));

    float3 currentCenter = max(0.0f, gCurrentColor.Load(int3(pixelCoord, 0)).rgb);

    if (gTAAFirstFrame != 0)
    {
        return float4(currentCenter, 1.0f);
    }

    float closestDepth = 1.0f;
    int2 closestCoord = pixelCoord;

    float3 minColor = float3(1e10f, 1e10f, 1e10f);
    float3 maxColor = float3(-1e10f, -1e10f, -1e10f);
    float3 m1 = float3(0.0f, 0.0f, 0.0f);
    float3 m2 = float3(0.0f, 0.0f, 0.0f);
    float3 centerYCoCg = float3(0.0f, 0.0f, 0.0f);

    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx)
        {
            int2 sc = clamp(pixelCoord + int2(dx, dy), int2(0, 0), texSize - int2(1, 1));
            float d = gDepthMap.Load(int3(sc, 0));
            if (d < closestDepth)
            {
                closestDepth = d;
                closestCoord = sc;
            }

            float3 c = max(0.0f, gCurrentColor.Load(int3(sc, 0)).rgb);
            float3 cYCoCg = RGBToYCoCg(ToneCompress(c));

            if (dx == 0 && dy == 0)
                centerYCoCg = cYCoCg;

            minColor = min(minColor, cYCoCg);
            maxColor = max(maxColor, cYCoCg);
            m1 += cYCoCg;
            m2 += cYCoCg * cYCoCg;
        }
    }

    float2 uv = pin.TexC;
    float2 historyUV = uv;

    if (gTAAEnableReprojection != 0)
    {
        if (closestDepth < 1.0f)
        {
            float2 velocity = gVelocityMap.Load(int3(closestCoord, 0)).xy;
            historyUV = uv - velocity;
        }
        else
        {
            float2 ndcXY = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
            float4 farRaw = mul(float4(ndcXY, 1.0f, 1.0f), gInvViewProj);
            float3 viewDir = normalize(farRaw.xyz / farRaw.w - gEyePosW);
            float4 prevClip = mul(float4(viewDir, 0.0f), gPrevUnjitteredViewProj);
            if (prevClip.w > 1e-4f)
                historyUV = (prevClip.xy / prevClip.w) * float2(0.5f, -0.5f) + 0.5f;
            else
                historyUV = -1.0f;
        }
    }

    if (historyUV.x < 0.0f || historyUV.x > 1.0f || historyUV.y < 0.0f || historyUV.y > 1.0f)
    {
        return float4(currentCenter, 1.0f);
    }

    float3 historyRGB = SampleHistoryCatmullRom(historyUV, gRenderTargetSize);
    if (any(isnan(historyRGB)) || any(isinf(historyRGB)))
        return float4(currentCenter, 1.0f);

    float3 historyYCoCg = RGBToYCoCg(ToneCompress(historyRGB));

    if (gTAAEnableClamping != 0)
    {
        if (gTAAClampMode == 0)
        {
            float3 mu = m1 / 9.0f;
            float3 sigma = sqrt(max(0.0f, m2 / 9.0f - mu * mu));
            float gamma = 1.25f;
            float3 varMin = max(minColor, mu - gamma * sigma);
            float3 varMax = min(maxColor, mu + gamma * sigma);
            historyYCoCg = ClipAABB(varMin, varMax, historyYCoCg);
        }
        else
        {
            historyYCoCg = clamp(historyYCoCg, minColor, maxColor);
        }
    }

    float alpha = saturate(gTAABlendFactor);
    float3 resolvedYCoCg = lerp(historyYCoCg, centerYCoCg, alpha);
    float3 resolvedRGB = ToneUncompress(YCoCgToRGB(resolvedYCoCg));

    return float4(max(0.0f, resolvedRGB), 1.0f);
}