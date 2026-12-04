Texture2D gInputColor : register(t0);
Texture2D<float> gDepthMap : register(t1);
Texture2D<float2> gVelocityMap : register(t2);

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

    float2 gDisplayTargetSize;
    float2 gInvDisplayTargetSize;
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

float ComputeSobelEdge(float2 uv)
{
    float2 d = gInvRenderTargetSize;
    float lin[3][3];
    [unroll]
    for (int dy = 0; dy < 3; ++dy)
    {
        [unroll]
        for (int dx = 0; dx < 3; ++dx)
        {
            float2 off = float2(dx - 1, dy - 1) * d;
            float depth01 = gDepthMap.Sample(gsamLinearClamp, uv + off);
            lin[dy][dx] = (gNearZ * gFarZ) / (gFarZ - depth01 * (gFarZ - gNearZ));
        }
    }

    float gx = -lin[0][0] + lin[0][2] - 2.0f * lin[1][0] + 2.0f * lin[1][2] - lin[2][0] + lin[2][2];
    float gy = -lin[0][0] - 2.0f * lin[0][1] - lin[0][2] + lin[2][0] + 2.0f * lin[2][1] + lin[2][2];
    float edge = sqrt(gx * gx + gy * gy);

    float centerDepth = max(lin[1][1], 0.001f);
    return saturate(edge / (centerDepth * 0.1f));
}

float Hash21(float2 p)
{
    return frac(sin(dot(p, float2(127.1f, 311.7f))) * 43758.5453f);
}

float FilmGrain(float2 uv, float time)
{
    float frame = floor(time * 24.0f);
    return Hash21(uv * gDisplayTargetSize + frame) * 2.0f - 1.0f;
}

float VCRDistortX(float2 uv, float time)
{
    float slowBand = floor(uv.y * 8.0f + time * 0.8f);
    float slowRand = Hash21(float2(slowBand, floor(time * 2.0f)));
    float slowShift = (slowRand - 0.5f) * 0.03f;

    float fastBand = floor(uv.y * 60.0f + time * 3.0f);
    float fastRand = Hash21(float2(fastBand, floor(time * 8.0f)));
    float fastShift = (fastRand > 0.88f) ? (fastRand - 0.88f) * 0.18f : 0.0f;

    return slowShift + fastShift;
}

float4 PS(VertexOut pin) : SV_Target
{
    int2 dispSize = max(int2(1, 1), int2(gDisplayTargetSize));
    int2 pixelCoord = clamp(int2(pin.PosH.xy), int2(0, 0), dispSize - int2(1, 1));

    if (gVisualizeMotionVectors != 0)
    {
        float2 velPx = gVelocityMap.SampleLevel(gsamPointClamp, pin.TexC, 0).xy * gRenderTargetSize;
        float3 mvColor = float3(
            abs(velPx.x),
            abs(velPx.y),
            (max(0.0f, -velPx.x) + max(0.0f, -velPx.y)) * 0.5f
        ) * 0.25f;
        return float4(saturate(mvColor), 1.0f);
    }

    float2 uv = pin.TexC;
    float3 hdrColor;

    if (gVCRFilter != 0)
    {
        float2 uvFX = uv;
        uvFX.x = frac(uvFX.x + VCRDistortX(uvFX, gTotalTime));
        float2 fromCenter = uvFX - 0.5f;
        float strength = length(fromCenter) * 0.006f + 0.0015f;
        float2 chromaOffset = float2(strength, 0.0f);

        float r = gInputColor.SampleLevel(gsamLinearClamp, uvFX + chromaOffset, 0).r;
        float g = gInputColor.SampleLevel(gsamLinearClamp, uvFX, 0).g;
        float b = gInputColor.SampleLevel(gsamLinearClamp, uvFX - chromaOffset, 0).b;
        hdrColor = float3(r, g, b);
    }
    else
    {
        hdrColor = gInputColor.Load(int3(pixelCoord, 0)).rgb;
    }

    float3 color = hdrColor / (hdrColor + 1.0f);

    if (gEdgeDetection != 0)
    {
        const int radius = 1;
        float edge = 0.0f;
        [unroll]
        for (int ey = -radius; ey <= radius; ++ey)
        {
            [unroll]
            for (int ex = -radius; ex <= radius; ++ex)
            {
                float2 off = float2(ex, ey) * gInvDisplayTargetSize;
                edge = max(edge, ComputeSobelEdge(uv + off));
            }
        }
        color = lerp(color, float3(0.0f, 0.0f, 0.0f), edge * 0.97f);
    }

    if (gVCRFilter != 0)
    {
        float bandA = sin((uv.y * 6.0f - gTotalTime * 0.5f) * 6.28318f) * 0.5f + 0.5f;
        float bandB = sin((uv.y * 18.0f + gTotalTime * 1.1f) * 6.28318f) * 0.5f + 0.5f;
        color *= lerp(0.75f, 1.0f, lerp(bandA, bandB, 0.4f));
        color += FilmGrain(uv, gTotalTime) * 0.035f;
        color *= float3(0.96f, 0.98f, 1.04f);
        float2 fc = uv - 0.5f;
        color *= saturate(1.0f - dot(fc, fc) * 1.2f);
    }

    color = pow(max(color, 0.0001f), 1.0f / gGamma);
    return float4(color, 1.0f);
}