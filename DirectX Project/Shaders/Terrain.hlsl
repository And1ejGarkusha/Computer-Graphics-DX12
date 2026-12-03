Texture2D gTerrainNormalMap : register(t1);

SamplerState gsamLinearWrap : register(s2);
SamplerState gsamAnisoClamp : register(s5);

cbuffer cbPerObject : register(b0)
{
    float4x4 gWorld;
    float4x4 gPrevWorld;
    float4x4 gTexTransform;
    int gTerrainFlags;
    float gBillboardHalfW;
    float gBillboardHalfH;
    float gObjPad;
};

cbuffer cbPass : register(b1)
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

cbuffer cbMaterial : register(b2)
{
    float4 gDiffuseAlbedo;
    float3 gFresnelR0;
    float gRoughness;
    float4x4 gMatTransform;
    float gDispScale;
    float gMetallic;
    float AOScale;
    float _padding;
};

struct VertexIn
{
    float3 PosL : POSITION;
    float3 NormalL : NORMAL;
    float2 TexC : TEXCOORD0;
    float3 TangentL : TANGENT;
    float2 Color : COLOR;
};

struct VertexOut
{
    float4 PosH : SV_POSITION;
    float3 PosW : POSITION;
    float3 NormalW : NORMAL;
    float2 TexC : TEXCOORD0;
    float2 LodHeight : TEXCOORD1;
    float4 CurrPosH : TEXCOORD2;
    float4 PrevPosH : TEXCOORD3;
};

struct GBufferOut
{
    float4 Albedo : SV_Target0;
    float4 Normal : SV_Target1;
    float2 Velocity : SV_Target2;
};

VertexOut VS(VertexIn vin)
{
    VertexOut vout;
    float4 posW = mul(float4(vin.PosL, 1.0f), gWorld);
    float4 prevPosW = mul(float4(vin.PosL, 1.0f), gPrevWorld);

    vout.PosW = posW.xyz;
    vout.PosH = mul(posW, gViewProj);
    vout.CurrPosH = mul(posW, gUnjitteredViewProj);
    vout.PrevPosH = mul(prevPosW, gPrevUnjitteredViewProj);
    vout.NormalW = mul(vin.NormalL, (float3x3) gWorld);
    vout.TexC = vin.TexC;
    vout.LodHeight = vin.Color;
    return vout;
}

float Hash12(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031f);
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.x + p3.y) * p3.z);
}

float ValueNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0f - 2.0f * f);
    float a = Hash12(i);
    float b = Hash12(i + float2(1, 0));
    float c = Hash12(i + float2(0, 1));
    float d = Hash12(i + float2(1, 1));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float3 SrgbToLinear(float3 c)
{
    return pow(c, 2.2f);
}

static const float3 kLodColors[8] =
{
    float3(0.55f, 0.55f, 0.65f),
    float3(0.25f, 0.35f, 0.85f),
    float3(0.15f, 0.70f, 0.90f),
    float3(0.25f, 0.85f, 0.35f),
    float3(0.95f, 0.85f, 0.20f),
    float3(0.95f, 0.35f, 0.20f),
    float3(0.90f, 0.20f, 0.80f),
    float3(1.00f, 1.00f, 1.00f)
};

GBufferOut PS(VertexOut pin)
{
    float3 N = gTerrainNormalMap.Sample(gsamAnisoClamp, pin.TexC).xyz * 2.0f - 1.0f;
    if (gTerrainFlags & 2)
        N = pin.NormalW;
    N = normalize(N);

    float h = pin.LodHeight.y;
    float slope = 1.0f - saturate(N.y);

    float n1 = ValueNoise(pin.PosW.xz * 0.05f);
    float n2 = ValueNoise(pin.PosW.xz * 0.6f);
    float variation = 0.85f + 0.3f * (0.6f * n1 + 0.4f * n2);

    float3 grass = SrgbToLinear(float3(0.30f, 0.40f, 0.16f));
    float3 dryGrass = SrgbToLinear(float3(0.48f, 0.45f, 0.26f));
    float3 rock = SrgbToLinear(float3(0.42f, 0.38f, 0.34f));
    float3 snow = SrgbToLinear(float3(0.92f, 0.93f, 0.96f));

    float3 albedo = lerp(grass, dryGrass, smoothstep(0.25f, 0.55f, h + (n1 - 0.5f) * 0.15f));
    float rockMask = smoothstep(0.18f, 0.32f, slope + (n2 - 0.5f) * 0.08f);
    albedo = lerp(albedo, rock, rockMask);
    float snowMask = smoothstep(0.72f, 0.80f, h + (n1 - 0.5f) * 0.08f) * (1.0f - smoothstep(0.35f, 0.5f, slope));
    albedo = lerp(albedo, snow, snowMask);
    albedo *= variation * gDiffuseAlbedo.rgb;

    float roughness = lerp(gRoughness, 0.45f, snowMask);

    if (gTerrainFlags & 1)
    {
        int lod = (int) round(pin.LodHeight.x);
        albedo = lerp(albedo, SrgbToLinear(kLodColors[clamp(lod, 0, 7)]), 0.7f);
    }

    float2 currUV = (pin.CurrPosH.xy / pin.CurrPosH.w) * float2(0.5f, -0.5f) + 0.5f;
    float2 prevUV = (pin.PrevPosH.xy / pin.PrevPosH.w) * float2(0.5f, -0.5f) + 0.5f;

    GBufferOut gout;
    gout.Albedo = float4(albedo, roughness);
    gout.Normal = float4(N * 0.5f + 0.5f, gMetallic);
    gout.Velocity = currUV - prevUV;
    return gout;
}