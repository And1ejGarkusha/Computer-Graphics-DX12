Texture2DArray gVoxelAlbedoArray : register(t0);
Texture2DArray gVoxelNormalArray : register(t1);

SamplerState gsamLinearWrap : register(s2);
SamplerState gsamLinearClamp : register(s3);
SamplerState gsamAnisoWrap : register(s4);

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
    float2 Color : COLOR;
    float4 CurrPosH : TEXCOORD0;
    float4 PrevPosH : TEXCOORD1;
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
    vout.Color = vin.Color;
    return vout;
}

float Hash13(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.zyx + 31.32f);
    return frac((p.x + p.y) * p.z);
}

float ValueNoise3D(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * (3.0f - 2.0f * f);

    float n000 = Hash13(i + float3(0, 0, 0));
    float n100 = Hash13(i + float3(1, 0, 0));
    float n010 = Hash13(i + float3(0, 1, 0));
    float n110 = Hash13(i + float3(1, 1, 0));
    float n001 = Hash13(i + float3(0, 0, 1));
    float n101 = Hash13(i + float3(1, 0, 1));
    float n011 = Hash13(i + float3(0, 1, 1));
    float n111 = Hash13(i + float3(1, 1, 1));

    float nx00 = lerp(n000, n100, u.x);
    float nx10 = lerp(n010, n110, u.x);
    float nx01 = lerp(n001, n101, u.x);
    float nx11 = lerp(n011, n111, u.x);

    return lerp(lerp(nx00, nx10, u.y), lerp(nx01, nx11, u.y), u.z);
}

void SampleTriplanarLayer(
    int slice,
    float3 N,
    float3 blend,
    float2 uvX, float2 ddxX, float2 ddyX,
    float2 uvY, float2 ddxY, float2 ddyY,
    float2 uvZ, float2 ddxZ, float2 ddyZ,
    out float3 outAlbedo,
    out float3 outNormalW,
    out float outRoughness)
{
    float3 cX = gVoxelAlbedoArray.SampleGrad(gsamAnisoWrap, float3(uvX, (float) slice), ddxX, ddyX).rgb;
    float3 cY = gVoxelAlbedoArray.SampleGrad(gsamAnisoWrap, float3(uvY, (float) slice), ddxY, ddyY).rgb;
    float3 cZ = gVoxelAlbedoArray.SampleGrad(gsamAnisoWrap, float3(uvZ, (float) slice), ddxZ, ddyZ).rgb;
    outAlbedo = cX * blend.x + cY * blend.y + cZ * blend.z;

    float4 nrX = gVoxelNormalArray.SampleGrad(gsamAnisoWrap, float3(uvX, (float) slice), ddxX, ddyX);
    float4 nrY = gVoxelNormalArray.SampleGrad(gsamAnisoWrap, float3(uvY, (float) slice), ddxY, ddyY);
    float4 nrZ = gVoxelNormalArray.SampleGrad(gsamAnisoWrap, float3(uvZ, (float) slice), ddxZ, ddyZ);

    outRoughness = nrX.a * blend.x + nrY.a * blend.y + nrZ.a * blend.z;

    float3 tnX = nrX.xyz * 2.0f - 1.0f;
    float3 tnY = nrY.xyz * 2.0f - 1.0f;
    float3 tnZ = nrZ.xyz * 2.0f - 1.0f;

    tnX = float3(tnX.xy + N.zy, abs(tnX.z) * N.x);
    tnY = float3(tnY.xy + N.xz, abs(tnY.z) * N.y);
    tnZ = float3(tnZ.xy + N.xy, abs(tnZ.z) * N.z);

    outNormalW = normalize(tnX.zyx * blend.x + tnY.xzy * blend.y + tnZ.xyz * blend.z);
}

GBufferOut PS(VertexOut pin)
{
    float3 N = normalize(pin.NormalW);
    if (gTerrainFlags & 2)
    {
        float3 faceCross = cross(ddx(pin.PosW), ddy(pin.PosW));
        float len2 = dot(faceCross, faceCross);
        if (len2 > 1e-10f)
        {
            float3 flatN = faceCross * rsqrt(len2);
            if (dot(flatN, N) < 0.0f)
                flatN = -flatN;
            N = flatN;
        }
    }

    float3 blend = abs(N);
    blend = pow(blend, 4.0f);
    blend /= max(blend.x + blend.y + blend.z, 1e-5f);

    static const float kTexScale = 0.085f;
    float2 uvX = pin.PosW.zy * kTexScale;
    float2 uvY = pin.PosW.xz * kTexScale;
    float2 uvZ = pin.PosW.xy * kTexScale;

    float2 ddxX = ddx(uvX), ddyX = ddy(uvX);
    float2 ddxY = ddx(uvY), ddyY = ddy(uvY);
    float2 ddxZ = ddx(uvZ), ddyZ = ddy(uvZ);

    float nMacro = ValueNoise3D(pin.PosW * 0.025f) - 0.5f;
    float nTint = ValueNoise3D(pin.PosW * 0.07f + 17.3f);
    float macroMod = 0.84f + 0.32f * nTint;

    float h = pin.PosW.y + nMacro * 16.0f;
    float upward = N.y;
    float outside = 1.0f - saturate(pin.Color.y * 1.4f);

    float wSnow = smoothstep(56.0f, 84.0f, h) * smoothstep(0.42f, 0.72f, upward) * outside;
    float wGrass = smoothstep(0.56f, 0.80f, upward)
                 * (1.0f - smoothstep(42.0f, 68.0f, h))
                 * smoothstep(-4.0f, 10.0f, h)
                 * outside;
    float wDirt = smoothstep(0.52f, 0.82f, upward)
                 * (1.0f - wSnow)
                 * (1.0f - wGrass)
                 * (1.0f - smoothstep(6.0f, 24.0f, h));
    float wRock = saturate(1.0f - wSnow - wGrass - wDirt);

    float wSum = max(wDirt + wGrass + wRock + wSnow, 1e-5f);
    wDirt /= wSum;
    wGrass /= wSum;
    wRock /= wSum;
    wSnow /= wSum;

    float3 totalAlbedo = 0.0f;
    float3 totalNormal = 0.0f;
    float totalRough = 0.0f;

    float3 a, nW;
    float r;

    if (wDirt > 0.01f)
    {
        SampleTriplanarLayer(0, N, blend, uvX, ddxX, ddyX, uvY, ddxY, ddyY, uvZ, ddxZ, ddyZ, a, nW, r);
        totalAlbedo += a * wDirt;
        totalNormal += nW * wDirt;
        totalRough += r * wDirt;
    }
    if (wGrass > 0.01f)
    {
        SampleTriplanarLayer(1, N, blend, uvX, ddxX, ddyX, uvY, ddxY, ddyY, uvZ, ddxZ, ddyZ, a, nW, r);
        totalAlbedo += a * wGrass;
        totalNormal += nW * wGrass;
        totalRough += r * wGrass;
    }
    if (wRock > 0.01f)
    {
        SampleTriplanarLayer(2, N, blend, uvX, ddxX, ddyX, uvY, ddxY, ddyY, uvZ, ddxZ, ddyZ, a, nW, r);
        totalAlbedo += a * wRock;
        totalNormal += nW * wRock;
        totalRough += r * wRock;
    }
    if (wSnow > 0.01f)
    {
        SampleTriplanarLayer(3, N, blend, uvX, ddxX, ddyX, uvY, ddxY, ddyY, uvZ, ddxZ, ddyZ, a, nW, r);
        totalAlbedo += a * wSnow;
        totalNormal += nW * wSnow;
        totalRough += r * wSnow;
    }

    float3 finalN = normalize(totalNormal);
    if (gTerrainFlags & 2)
        finalN = N;

    float ao = saturate(pin.Color.x);
    float3 finalAlbedo = totalAlbedo * macroMod * ao * gDiffuseAlbedo.rgb;

    if (gTerrainFlags & 1)
        finalAlbedo = lerp(finalAlbedo, blend, 0.78f);

    float2 currUV = (pin.CurrPosH.xy / pin.CurrPosH.w) * float2(0.5f, -0.5f) + 0.5f;
    float2 prevUV = (pin.PrevPosH.xy / pin.PrevPosH.w) * float2(0.5f, -0.5f) + 0.5f;

    GBufferOut gout;
    gout.Albedo = float4(finalAlbedo, totalRough);
    gout.Normal = float4(finalN * 0.5f + 0.5f, gMetallic);
    gout.Velocity = currUV - prevUV;
    return gout;
}