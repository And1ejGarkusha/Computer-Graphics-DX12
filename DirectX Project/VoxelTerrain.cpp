#include "VoxelTerrain.h"
#include "MarchingCubes.h"
#include <algorithm>
#include <array>
#include <cmath>

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace
{
    inline int FastFloor(float x)
    {
        int i = (int)x;
        return (x < (float)i) ? (i - 1) : i;
    }

    inline int ClampI(int x, int lo, int hi)
    {
        return x < lo ? lo : (x > hi ? hi : x);
    }

    inline float ClampF(float x, float lo, float hi)
    {
        return x < lo ? lo : (x > hi ? hi : x);
    }

    inline float LerpF(float a, float b, float t)
    {
        return a + (b - a) * t;
    }

    inline float SmoothStep(float e0, float e1, float x)
    {
        float t = ClampF((x - e0) / (e1 - e0), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    inline float Quintic(float t)
    {
        return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    }

    inline uint32_t HashMix(uint32_t h)
    {
        h ^= h >> 16;
        h *= 0x7feb352du;
        h ^= h >> 15;
        h *= 0x846ca68bu;
        h ^= h >> 16;
        return h;
    }

    inline uint32_t Hash2(int x, int z, uint32_t seed)
    {
        uint32_t h = seed;
        h ^= (uint32_t)x * 0x9e3779b1u;
        h = HashMix(h);
        h ^= (uint32_t)z * 0x85ebca77u;
        return HashMix(h);
    }

    inline uint32_t Hash3(int x, int y, int z, uint32_t seed)
    {
        uint32_t h = seed;
        h ^= (uint32_t)x * 0x9e3779b1u;
        h = HashMix(h);
        h ^= (uint32_t)y * 0x85ebca77u;
        h = HashMix(h);
        h ^= (uint32_t)z * 0xc2b2ae3du;
        return HashMix(h);
    }

    inline float Grad2(uint32_t h, float x, float z)
    {
        static constexpr float kG[8][2] =
        {
            {  1.0f,  0.0f }, { -1.0f,  0.0f }, {  0.0f,  1.0f }, {  0.0f, -1.0f },
            {  0.70710678f,  0.70710678f }, { -0.70710678f,  0.70710678f },
            {  0.70710678f, -0.70710678f }, { -0.70710678f, -0.70710678f }
        };
        const float* g = kG[h & 7u];
        return g[0] * x + g[1] * z;
    }

    inline float Grad3(uint32_t h, float x, float y, float z)
    {
        uint32_t b = h & 15u;
        float u = (b < 8u) ? x : y;
        float v = (b < 4u) ? y : ((b == 12u || b == 14u) ? x : z);
        return (((b & 1u) == 0u) ? u : -u) + (((b & 2u) == 0u) ? v : -v);
    }

    float Perlin2D(float x, float z, uint32_t seed = 1337u)
    {
        int x0 = FastFloor(x);
        int z0 = FastFloor(z);
        float fx = x - (float)x0;
        float fz = z - (float)z0;

        float u = Quintic(fx);
        float v = Quintic(fz);

        float g00 = Grad2(Hash2(x0, z0, seed), fx, fz);
        float g10 = Grad2(Hash2(x0 + 1, z0, seed), fx - 1.0f, fz);
        float g01 = Grad2(Hash2(x0, z0 + 1, seed), fx, fz - 1.0f);
        float g11 = Grad2(Hash2(x0 + 1, z0 + 1, seed), fx - 1.0f, fz - 1.0f);

        return LerpF(LerpF(g00, g10, u), LerpF(g01, g11, u), v) * 1.414f;
    }

    float Perlin3D(float x, float y, float z, uint32_t seed = 4242u)
    {
        int x0 = FastFloor(x);
        int y0 = FastFloor(y);
        int z0 = FastFloor(z);
        float fx = x - (float)x0;
        float fy = y - (float)y0;
        float fz = z - (float)z0;

        float u = Quintic(fx);
        float v = Quintic(fy);
        float w = Quintic(fz);

        float n000 = Grad3(Hash3(x0, y0, z0, seed), fx, fy, fz);
        float n100 = Grad3(Hash3(x0 + 1, y0, z0, seed), fx - 1.0f, fy, fz);
        float n010 = Grad3(Hash3(x0, y0 + 1, z0, seed), fx, fy - 1.0f, fz);
        float n110 = Grad3(Hash3(x0 + 1, y0 + 1, z0, seed), fx - 1.0f, fy - 1.0f, fz);
        float n001 = Grad3(Hash3(x0, y0, z0 + 1, seed), fx, fy, fz - 1.0f);
        float n101 = Grad3(Hash3(x0 + 1, y0, z0 + 1, seed), fx - 1.0f, fy, fz - 1.0f);
        float n011 = Grad3(Hash3(x0, y0 + 1, z0 + 1, seed), fx, fy - 1.0f, fz - 1.0f);
        float n111 = Grad3(Hash3(x0 + 1, y0 + 1, z0 + 1, seed), fx - 1.0f, fy - 1.0f, fz - 1.0f);

        float nx00 = LerpF(n000, n100, u);
        float nx10 = LerpF(n010, n110, u);
        float nx01 = LerpF(n001, n101, u);
        float nx11 = LerpF(n011, n111, u);

        return LerpF(LerpF(nx00, nx10, v), LerpF(nx01, nx11, v), w);
    }

    float FBM2D(float x, float z, int octaves, uint32_t seed = 101u)
    {
        float sum = 0.0f, amp = 0.5f, norm = 0.0f, freq = 1.0f;
        for (int i = 0; i < octaves; ++i)
        {
            sum += amp * Perlin2D(x * freq, z * freq, seed + (uint32_t)i * 97u);
            norm += amp;
            amp *= 0.5f;
            freq *= 2.03f;
        }
        return sum / norm;
    }

    float RidgedFBM2D(float x, float z, int octaves, uint32_t seed = 202u)
    {
        float sum = 0.0f, amp = 0.5f, weight = 1.0f, norm = 0.0f, freq = 1.0f;
        for (int i = 0; i < octaves; ++i)
        {
            float n = 1.0f - std::fabs(Perlin2D(x * freq, z * freq, seed + (uint32_t)i * 131u));
            n = n * n * weight;
            weight = ClampF(n * 1.8f, 0.0f, 1.0f);
            sum += n * amp;
            norm += amp;
            amp *= 0.5f;
            freq *= 2.07f;
        }
        return ClampF(sum / norm, 0.0f, 1.0f);
    }

    float FBM3D(float x, float y, float z, int octaves, uint32_t seed = 303u)
    {
        float sum = 0.0f, amp = 0.5f, norm = 0.0f, freq = 1.0f;
        for (int i = 0; i < octaves; ++i)
        {
            sum += amp * Perlin3D(x * freq, y * freq, z * freq, seed + (uint32_t)i * 173u);
            norm += amp;
            amp *= 0.5f;
            freq *= 2.04f;
        }
        return sum / norm;
    }

    void EvaluateColumnBase(float wx, float wz, float& outBaseH, float& outMountain)
    {
        float warpX = FBM2D(wx * 0.0024f + 13.7f, wz * 0.0024f - 7.1f, 3, 111u) * 48.0f;
        float warpZ = FBM2D(wx * 0.0024f - 29.3f, wz * 0.0024f + 19.4f, 3, 222u) * 48.0f;

        float continent = FBM2D((wx + warpX) * 0.0014f, (wz + warpZ) * 0.0014f, 3, 333u);
        float mountain = SmoothStep(-0.22f, 0.42f, continent);

        float ridge = RidgedFBM2D((wx + warpX) * 0.0031f, (wz + warpZ) * 0.0031f, 5, 444u);
        float peak = std::pow(ridge, 1.4f) * (28.0f + 120.0f * mountain);
        float hills = FBM2D(wx * 0.0062f, wz * 0.0062f, 3, 555u) * 14.0f;

        float rawH = -6.0f + hills + peak;

        constexpr float stepH = 18.0f;
        float q = std::floor(rawH / stepH);
        float rem = (rawH / stepH) - q;
        float terraced = (q + SmoothStep(0.18f, 0.82f, rem)) * stepH;

        outBaseH = LerpF(rawH, terraced, 0.24f * mountain);
        outMountain = mountain;
    }

    float EvaluatePointDensity(
        float wx, float wy, float wz,
        float baseH, float mountain,
        float& outCaveFactor)
    {
        float density = wy - baseH;

        float overhangMask =
            SmoothStep(2.0f, 22.0f, wy) *
            (1.0f - SmoothStep(125.0f, 162.0f, wy)) *
            (0.38f + 0.62f * mountain);

        if (overhangMask > 0.001f && std::fabs(density) < 42.0f)
        {
            float n3 = FBM3D(wx * 0.015f, wy * 0.022f, wz * 0.015f, 4, 666u);
            density += n3 * 29.0f * overhangMask;
        }

        if (std::fabs(density) < 16.0f)
        {
            density += Perlin3D(wx * 0.055f, wy * 0.055f, wz * 0.055f, 777u) * 3.6f;
        }

        outCaveFactor = 0.0f;
        if (wy > -56.0f && wy < baseH + 18.0f)
        {
            float caveRegion = SmoothStep(-0.05f, 0.40f,
                FBM3D(wx * 0.005f, wy * 0.007f, wz * 0.005f, 2, 888u));
            if (caveRegion > 0.01f)
            {
                float c1 = FBM3D(wx * 0.013f + 41.2f, wy * 0.016f, wz * 0.013f - 17.5f, 2, 991u);
                float c2 = FBM3D(wx * 0.013f - 83.1f, wy * 0.016f + 29.4f, wz * 0.013f + 54.8f, 2, 992u);
                float tunnel = c1 * c1 + c2 * c2;
                float carveMask = SmoothStep(0.036f, 0.006f, tunnel) *
                    (0.35f + 0.65f * caveRegion) *
                    SmoothStep(-54.0f, -36.0f, wy);
                density += carveMask * 28.0f;
                outCaveFactor = ClampF(carveMask * SmoothStep(baseH + 4.0f, baseH - 12.0f, wy), 0.0f, 1.0f);
            }
        }

        if (wy < -52.0f)
            density -= (-52.0f - wy) * 1.5f;
        if (wy > 175.0f)
            density += (wy - 175.0f) * 1.5f;

        return density;
    }

    inline int WrapMod(int a, int period)
    {
        int r = a % period;
        return r < 0 ? r + period : r;
    }

    inline float Hash2Unit(int x, int y, int period, uint32_t seed)
    {
        uint32_t h = Hash2(WrapMod(x, period), WrapMod(y, period), seed);
        return (float)(h & 0x00FFFFFFu) / (float)0x01000000u;
    }

    float PeriodicNoise2D(float u, float v, int period, uint32_t seed)
    {
        float x = u * (float)period;
        float y = v * (float)period;
        int ix = FastFloor(x);
        int iy = FastFloor(y);
        float fx = x - (float)ix;
        float fy = y - (float)iy;
        float sx = Quintic(fx);
        float sy = Quintic(fy);

        float a = Hash2Unit(ix, iy, period, seed);
        float b = Hash2Unit(ix + 1, iy, period, seed);
        float c = Hash2Unit(ix, iy + 1, period, seed);
        float d = Hash2Unit(ix + 1, iy + 1, period, seed);
        return LerpF(LerpF(a, b, sx), LerpF(c, d, sx), sy);
    }

    float PeriodicFBM2D(float u, float v, int basePeriod, int octaves, uint32_t seed)
    {
        float sum = 0.0f, amp = 0.5f, norm = 0.0f;
        int p = basePeriod;
        for (int i = 0; i < octaves; ++i)
        {
            sum += amp * PeriodicNoise2D(u, v, p, seed + (uint32_t)i * 71u);
            norm += amp;
            amp *= 0.5f;
            p *= 2;
        }
        return sum / norm;
    }

    float PeriodicWorleyEdge(float u, float v, int period, uint32_t seed)
    {
        float x = u * (float)period;
        float y = v * (float)period;
        int ix = FastFloor(x);
        int iy = FastFloor(y);
        float fx = x - (float)ix;
        float fy = y - (float)iy;

        float d1 = 10.0f, d2 = 10.0f;
        for (int dy = -1; dy <= 1; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                float px = (float)dx + Hash2Unit(ix + dx, iy + dy, period, seed);
                float py = (float)dy + Hash2Unit(ix + dx, iy + dy, period, seed + 511u);
                float dist = std::sqrt((px - fx) * (px - fx) + (py - fy) * (py - fy));
                if (dist < d1) { d2 = d1; d1 = dist; }
                else if (dist < d2) { d2 = dist; }
            }
        }
        return ClampF(d2 - d1, 0.0f, 1.0f);
    }

    inline float SrgbToLin(float c) { return std::pow(ClampF(c, 0.0f, 1.0f), 2.2f); }
    inline float LinToSrgb(float c) { return std::pow(ClampF(c, 0.0f, 1.0f), 1.0f / 2.2f); }
}

VoxelTerrain::~VoxelTerrain()
{
    Shutdown();
}

void VoxelTerrain::Initialize(
    ID3D12Device* device,
    ID3D12GraphicsCommandList* cmdList,
    ID3D12DescriptorHeap* srvHeap,
    UINT albedoArraySrvSlot,
    UINT normalArraySrvSlot,
    UINT srvDescSize)
{
    (void)MarchingCubesTables::Get();

    mAlbedoArraySrvSlot = albedoArraySrvSlot;
    mNormalArraySrvSlot = normalArraySrvSlot;

    CreateProceduralTextureArrays(device, cmdList, srvHeap,
        albedoArraySrvSlot, normalArraySrvSlot, srvDescSize);

    mStopWorker = false;
    mWorkerThread = std::thread(&VoxelTerrain::WorkerLoop, this);

    WorkerScratch scratch;
    for (int cz = -kInitRadius; cz <= kInitRadius; ++cz)
    {
        for (int cx = -kInitRadius; cx <= kInitRadius; ++cx)
        {
            for (int cy = kMinCY; cy <= kMaxCY; ++cy)
            {
                VoxelChunkKey key{ cx, cy, cz };
                uint64_t gen = mNextGeneration++;
                mChunkGeneration[key] = gen;
                ChunkBuildResult res = BuildChunkCPU(key, gen, scratch);
                UploadSingleChunk(device, cmdList, std::move(res), 1);
            }
        }
    }
}

void VoxelTerrain::Shutdown()
{
    {
        std::lock_guard<std::mutex> lk(mQueueMutex);
        mStopWorker = true;
    }
    mQueueCv.notify_all();
    if (mWorkerThread.joinable())
        mWorkerThread.join();

    mPendingReleases.clear();
    mChunks.clear();
    mVisibleChunks.clear();
}

void VoxelTerrain::CreateProceduralTextureArrays(
    ID3D12Device* device,
    ID3D12GraphicsCommandList* cmdList,
    ID3D12DescriptorHeap* srvHeap,
    UINT albedoSlot,
    UINT normalSlot,
    UINT srvDescSize)
{
    constexpr int S = 256;
    constexpr int kSlices = 4;

    struct LayerData
    {
        std::vector<std::vector<float>> AlbedoRGB;
        std::vector<std::vector<float>> NormalRough;
        std::vector<int> MipSizes;
    };

    std::array<LayerData, kSlices> layers;
    int mipCount = 0;

    for (int slice = 0; slice < kSlices; ++slice)
    {
        LayerData& L = layers[slice];
        std::vector<float> heightMap((size_t)S * S);
        L.AlbedoRGB.emplace_back((size_t)S * S * 3);
        L.NormalRough.emplace_back((size_t)S * S * 4);
        L.MipSizes.push_back(S);

        for (int y = 0; y < S; ++y)
        {
            float v = (float)y / (float)S;
            for (int x = 0; x < S; ++x)
            {
                float u = (float)x / (float)S;
                size_t idx = (size_t)y * S + x;

                float f1 = PeriodicFBM2D(u, v, 8, 4, 1000u + (uint32_t)slice * 300u);
                float f2 = PeriodicFBM2D(u, v, 16, 3, 2000u + (uint32_t)slice * 300u);

                float r = 0.5f, g = 0.5f, b = 0.5f, rough = 0.8f, h = f1;

                if (slice == 0)
                {
                    float pebbles = PeriodicWorleyEdge(u, v, 12, 4100u);
                    float pebbleBump = SmoothStep(0.02f, 0.30f, pebbles);
                    h = 0.55f * f1 + 0.45f * pebbleBump;
                    float shade = 0.65f + 0.45f * h;
                    r = 0.36f * shade;
                    g = 0.28f * shade;
                    b = 0.21f * shade;
                    rough = LerpF(0.95f, 0.78f, pebbleBump);
                }
                else if (slice == 1)
                {
                    float blades = PeriodicFBM2D(u * 2.0f, v * 0.5f, 16, 3, 5200u);
                    float moss = PeriodicFBM2D(u, v, 6, 3, 5300u);
                    h = 0.45f * f1 + 0.55f * blades;
                    float dry = SmoothStep(0.45f, 0.72f, moss);
                    r = LerpF(0.16f, 0.34f, dry) * (0.78f + 0.42f * h);
                    g = LerpF(0.32f, 0.36f, dry) * (0.78f + 0.42f * h);
                    b = LerpF(0.10f, 0.14f, dry) * (0.78f + 0.42f * h);
                    rough = LerpF(0.88f, 0.74f, h);
                }
                else if (slice == 2)
                {
                    float cracks = PeriodicWorleyEdge(u, v * 1.4f, 6, 6100u);
                    float crackMask = SmoothStep(0.01f, 0.22f, cracks);
                    float strata = PeriodicFBM2D(u * 0.5f, v * 2.0f + f1 * 0.15f, 8, 4, 6200u);
                    h = 0.35f * f2 + 0.35f * strata + 0.30f * crackMask;
                    float shade = (0.55f + 0.55f * h) * LerpF(0.50f, 1.0f, crackMask);
                    r = 0.34f * shade;
                    g = 0.32f * shade;
                    b = 0.30f * shade;
                    rough = LerpF(0.88f, 0.62f, h);
                }
                else
                {
                    float drift = PeriodicFBM2D(u * 0.5f, v * 2.0f, 6, 3, 7100u);
                    float sparkle = PeriodicNoise2D(u, v, 64, 7200u);
                    h = 0.65f * drift + 0.35f * f2;
                    float lum = 0.85f + 0.13f * h;
                    r = lum * 0.94f;
                    g = lum * 0.96f;
                    b = lum * 1.00f;
                    rough = ClampF(0.46f - 0.16f * sparkle, 0.25f, 0.55f);
                }

                heightMap[idx] = h;
                L.AlbedoRGB[0][idx * 3 + 0] = SrgbToLin(r);
                L.AlbedoRGB[0][idx * 3 + 1] = SrgbToLin(g);
                L.AlbedoRGB[0][idx * 3 + 2] = SrgbToLin(b);
                L.NormalRough[0][idx * 4 + 3] = rough;
            }
        }

        const float strength = (slice == 2) ? 4.5f : (slice == 3 ? 1.8f : 3.2f);
        for (int y = 0; y < S; ++y)
        {
            int ym = (y - 1 + S) % S;
            int yp = (y + 1) % S;
            for (int x = 0; x < S; ++x)
            {
                int xm = (x - 1 + S) % S;
                int xp = (x + 1) % S;
                float dhdx = (heightMap[(size_t)y * S + xp] - heightMap[(size_t)y * S + xm]) * strength;
                float dhdy = (heightMap[(size_t)yp * S + x] - heightMap[(size_t)ym * S + x]) * strength;
                XMVECTOR n = XMVector3Normalize(XMVectorSet(-dhdx, -dhdy, 1.0f, 0.0f));
                XMFLOAT3 nf;
                XMStoreFloat3(&nf, n);
                size_t idx = (size_t)y * S + x;
                L.NormalRough[0][idx * 4 + 0] = nf.x;
                L.NormalRough[0][idx * 4 + 1] = nf.y;
                L.NormalRough[0][idx * 4 + 2] = nf.z;
            }
        }

        while (L.MipSizes.back() > 1)
        {
            int ps = L.MipSizes.back();
            int ns = (std::max)(1, ps / 2);
            const auto& prevA = L.AlbedoRGB.back();
            const auto& prevN = L.NormalRough.back();
            std::vector<float> nextA((size_t)ns * ns * 3);
            std::vector<float> nextN((size_t)ns * ns * 4);

            for (int y = 0; y < ns; ++y)
            {
                for (int x = 0; x < ns; ++x)
                {
                    float ar = 0, ag = 0, ab = 0, rough = 0;
                    XMVECTOR nSum = XMVectorZero();
                    for (int dy = 0; dy < 2; ++dy)
                    {
                        for (int dx = 0; dx < 2; ++dx)
                        {
                            int sx = (std::min)(2 * x + dx, ps - 1);
                            int sy = (std::min)(2 * y + dy, ps - 1);
                            size_t si = (size_t)sy * ps + sx;
                            ar += prevA[si * 3 + 0];
                            ag += prevA[si * 3 + 1];
                            ab += prevA[si * 3 + 2];
                            nSum = XMVectorAdd(nSum, XMVectorSet(prevN[si * 4 + 0], prevN[si * 4 + 1], prevN[si * 4 + 2], 0.0f));
                            rough += prevN[si * 4 + 3];
                        }
                    }
                    size_t di = (size_t)y * ns + x;
                    nextA[di * 3 + 0] = ar * 0.25f;
                    nextA[di * 3 + 1] = ag * 0.25f;
                    nextA[di * 3 + 2] = ab * 0.25f;
                    XMFLOAT3 nf;
                    XMStoreFloat3(&nf, XMVector3Normalize(nSum));
                    nextN[di * 4 + 0] = nf.x;
                    nextN[di * 4 + 1] = nf.y;
                    nextN[di * 4 + 2] = nf.z;
                    nextN[di * 4 + 3] = rough * 0.25f;
                }
            }

            L.AlbedoRGB.push_back(std::move(nextA));
            L.NormalRough.push_back(std::move(nextN));
            L.MipSizes.push_back(ns);
        }
        mipCount = (int)L.MipSizes.size();
    }

    auto uploadArray = [&](bool isAlbedo, DXGI_FORMAT fmt, UINT srvSlot, ComPtr<ID3D12Resource>& outTex)
        {
            const UINT totalSubs = (UINT)(kSlices * mipCount);
            std::vector<std::vector<uint8_t>> packed(totalSubs);
            std::vector<D3D12_SUBRESOURCE_DATA> sub(totalSubs);

            for (int s = 0; s < kSlices; ++s)
            {
                const LayerData& L = layers[s];
                for (int m = 0; m < mipCount; ++m)
                {
                    const int ms = L.MipSizes[m];
                    const UINT subIdx = D3D12CalcSubresource((UINT)m, (UINT)s, 0, (UINT)mipCount, (UINT)kSlices);
                    packed[subIdx].resize((size_t)ms * ms * 4);
                    for (size_t i = 0; i < (size_t)ms * ms; ++i)
                    {
                        if (isAlbedo)
                        {
                            packed[subIdx][i * 4 + 0] = (uint8_t)(LinToSrgb(L.AlbedoRGB[m][i * 3 + 0]) * 255.0f + 0.5f);
                            packed[subIdx][i * 4 + 1] = (uint8_t)(LinToSrgb(L.AlbedoRGB[m][i * 3 + 1]) * 255.0f + 0.5f);
                            packed[subIdx][i * 4 + 2] = (uint8_t)(LinToSrgb(L.AlbedoRGB[m][i * 3 + 2]) * 255.0f + 0.5f);
                            packed[subIdx][i * 4 + 3] = 255;
                        }
                        else
                        {
                            packed[subIdx][i * 4 + 0] = (uint8_t)(ClampF(L.NormalRough[m][i * 4 + 0] * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                            packed[subIdx][i * 4 + 1] = (uint8_t)(ClampF(L.NormalRough[m][i * 4 + 1] * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                            packed[subIdx][i * 4 + 2] = (uint8_t)(ClampF(L.NormalRough[m][i * 4 + 2] * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                            packed[subIdx][i * 4 + 3] = (uint8_t)(ClampF(L.NormalRough[m][i * 4 + 3], 0.0f, 1.0f) * 255.0f + 0.5f);
                        }
                    }
                    sub[subIdx].pData = packed[subIdx].data();
                    sub[subIdx].RowPitch = (LONG_PTR)ms * 4;
                    sub[subIdx].SlicePitch = sub[subIdx].RowPitch * ms;
                }
            }

            D3D12_RESOURCE_DESC td = {};
            td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            td.Width = (UINT64)S;
            td.Height = (UINT)S;
            td.DepthOrArraySize = (UINT16)kSlices;
            td.MipLevels = (UINT16)mipCount;
            td.Format = fmt;
            td.SampleDesc.Count = 1;
            td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

            CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);
            ThrowIfFailed(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(outTex.GetAddressOf())));

            const UINT64 upSize = GetRequiredIntermediateSize(outTex.Get(), 0, totalSubs);
            ComPtr<ID3D12Resource> uploadBuf;
            CD3DX12_HEAP_PROPERTIES upHp(D3D12_HEAP_TYPE_UPLOAD);
            auto bufDesc = CD3DX12_RESOURCE_DESC::Buffer(upSize);
            ThrowIfFailed(device->CreateCommittedResource(&upHp, D3D12_HEAP_FLAG_NONE, &bufDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(uploadBuf.GetAddressOf())));

            auto b0 = CD3DX12_RESOURCE_BARRIER::Transition(outTex.Get(),
                D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            cmdList->ResourceBarrier(1, &b0);
            UpdateSubresources(cmdList, outTex.Get(), uploadBuf.Get(), 0, 0, totalSubs, sub.data());
            auto b1 = CD3DX12_RESOURCE_BARRIER::Transition(outTex.Get(),
                D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            cmdList->ResourceBarrier(1, &b1);

            QueueRelease(std::move(uploadBuf), 1);

            D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
            sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sv.Format = fmt;
            sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            sv.Texture2DArray.MostDetailedMip = 0;
            sv.Texture2DArray.MipLevels = (UINT)mipCount;
            sv.Texture2DArray.FirstArraySlice = 0;
            sv.Texture2DArray.ArraySize = (UINT)kSlices;
            CD3DX12_CPU_DESCRIPTOR_HANDLE h(srvHeap->GetCPUDescriptorHandleForHeapStart(), (INT)srvSlot, srvDescSize);
            device->CreateShaderResourceView(outTex.Get(), &sv, h);
        };

    uploadArray(true, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, albedoSlot, mAlbedoArrayTex);
    uploadArray(false, DXGI_FORMAT_R8G8B8A8_UNORM, normalSlot, mNormalArrayTex);
}

float VoxelTerrain::SampleDensityWithEdits(float wx, float wy, float wz) const
{
    float baseH = 0.0f, mountain = 0.0f;
    EvaluateColumnBase(wx, wz, baseH, mountain);
    float caveFactor = 0.0f;
    float d = EvaluatePointDensity(wx, wy, wz, baseH, mountain, caveFactor);

    const float chunkWorld = kChunkCells * kVoxelSize;
    VoxelChunkKey ck{ FastFloor(wx / chunkWorld), FastFloor(wy / chunkWorld), FastFloor(wz / chunkWorld) };

    std::lock_guard<std::mutex> lk(mEditMutex);
    auto it = mEditsByChunk.find(ck);
    if (it != mEditsByChunk.end())
    {
        for (const VoxelBrushEdit& e : it->second)
        {
            float dx = wx - e.Center.x;
            float dy = wy - e.Center.y;
            float dz = wz - e.Center.z;
            float distSq = dx * dx + dy * dy + dz * dz;
            if (distSq < e.Radius * e.Radius)
            {
                float w = SmoothStep(e.Radius, 0.0f, std::sqrt(distSq));
                d += e.Strength * w;
            }
        }
    }
    return d;
}

float VoxelTerrain::SampleLoadedOrProceduralDensity(float wx, float wy, float wz) const
{
    const float chunkWorld = kChunkCells * kVoxelSize;
    int cx = FastFloor(wx / chunkWorld);
    int cy = FastFloor(wy / chunkWorld);
    int cz = FastFloor(wz / chunkWorld);

    auto it = mChunks.find(VoxelChunkKey{ cx, cy, cz });
    if (it != mChunks.end() && !it->second->Density.empty())
    {
        float lx = (wx - cx * chunkWorld) / kVoxelSize;
        float ly = (wy - cy * chunkWorld) / kVoxelSize;
        float lz = (wz - cz * chunkWorld) / kVoxelSize;

        int ix = ClampI(FastFloor(lx), 0, kChunkCells - 1);
        int iy = ClampI(FastFloor(ly), 0, kChunkCells - 1);
        int iz = ClampI(FastFloor(lz), 0, kChunkCells - 1);

        float fx = ClampF(lx - (float)ix, 0.0f, 1.0f);
        float fy = ClampF(ly - (float)iy, 0.0f, 1.0f);
        float fz = ClampF(lz - (float)iz, 0.0f, 1.0f);

        const auto& D = it->second->Density;
        constexpr int P = kPaddedDim;
        size_t base = ((size_t)(iz + 1) * P + (size_t)(iy + 1)) * P + (size_t)(ix + 1);

        float c000 = D[base];
        float c100 = D[base + 1];
        float c010 = D[base + P];
        float c110 = D[base + 1 + P];
        float c001 = D[base + P * P];
        float c101 = D[base + 1 + P * P];
        float c011 = D[base + P + P * P];
        float c111 = D[base + 1 + P + P * P];

        float x00 = LerpF(c000, c100, fx);
        float x10 = LerpF(c010, c110, fx);
        float x01 = LerpF(c001, c101, fx);
        float x11 = LerpF(c011, c111, fx);
        return LerpF(LerpF(x00, x10, fy), LerpF(x01, x11, fy), fz);
    }

    return SampleDensityWithEdits(wx, wy, wz);
}

bool VoxelTerrain::PopulateDensityGrid(
    const VoxelChunkKey& key,
    bool allowEarlyOut,
    WorkerScratch& scratch,
    std::vector<float>& outDensity,
    std::vector<uint8_t>& outCave) const
{
    const float chunkWorld = kChunkCells * kVoxelSize;
    const float originX = key.X * chunkWorld;
    const float originY = key.Y * chunkWorld;
    const float originZ = key.Z * chunkWorld;

    std::vector<VoxelBrushEdit> localEdits;
    {
        std::lock_guard<std::mutex> lk(mEditMutex);
        auto it = mEditsByChunk.find(key);
        if (it != mEditsByChunk.end())
            localEdits = it->second;
    }

    constexpr int P = kPaddedDim;
    scratch.ColBaseH.resize((size_t)P * P);
    scratch.ColMount.resize((size_t)P * P);

    float minColH = 1e30f;
    float maxColH = -1e30f;

    for (int gz = 0; gz < P; ++gz)
    {
        float wz = originZ + (gz - 1) * kVoxelSize;
        for (int gx = 0; gx < P; ++gx)
        {
            float wx = originX + (gx - 1) * kVoxelSize;
            float bh = 0.0f, mt = 0.0f;
            EvaluateColumnBase(wx, wz, bh, mt);
            scratch.ColBaseH[(size_t)gz * P + gx] = bh;
            scratch.ColMount[(size_t)gz * P + gx] = mt;
            minColH = (std::min)(minColH, bh);
            maxColH = (std::max)(maxColH, bh);
        }
    }

    const float wyMin = originY - kVoxelSize;
    const float wyMax = originY + (kChunkCells + 1) * kVoxelSize;

    if (allowEarlyOut && localEdits.empty())
    {
        if (wyMin > maxColH + 38.0f || wyMax < -56.0f)
            return false;
    }

    const size_t totalVoxels = (size_t)P * P * P;
    outDensity.resize(totalVoxels);
    outCave.resize(totalVoxels);

    bool hasSolid = false;
    bool hasAir = false;

    for (int gz = 0; gz < P; ++gz)
    {
        float wz = originZ + (gz - 1) * kVoxelSize;
        for (int gy = 0; gy < P; ++gy)
        {
            float wy = originY + (gy - 1) * kVoxelSize;
            size_t rowOffset = ((size_t)gz * P + (size_t)gy) * P;
            for (int gx = 0; gx < P; ++gx)
            {
                float wx = originX + (gx - 1) * kVoxelSize;
                size_t colIdx = (size_t)gz * P + gx;
                float cave = 0.0f;
                float d = EvaluatePointDensity(wx, wy, wz,
                    scratch.ColBaseH[colIdx], scratch.ColMount[colIdx], cave);

                for (const VoxelBrushEdit& e : localEdits)
                {
                    float dx = wx - e.Center.x;
                    float dy = wy - e.Center.y;
                    float dz = wz - e.Center.z;
                    float distSq = dx * dx + dy * dy + dz * dz;
                    if (distSq < e.Radius * e.Radius)
                    {
                        float w = SmoothStep(e.Radius, 0.0f, std::sqrt(distSq));
                        d += e.Strength * w;
                    }
                }

                size_t idx = rowOffset + (size_t)gx;
                outDensity[idx] = d;
                outCave[idx] = (uint8_t)ClampI((int)(cave * 255.0f + 0.5f), 0, 255);
                if (d < 0.0f) hasSolid = true;
                else          hasAir = true;
            }
        }
    }

    return hasSolid && hasAir;
}

void VoxelTerrain::ExtractMeshFromDensity(
    const VoxelChunkKey& key,
    const std::vector<float>& density,
    const std::vector<uint8_t>& caveFactor,
    WorkerScratch& scratch,
    std::vector<Vertex>& outVertices,
    std::vector<uint32_t>& outIndices) const
{
    outVertices.clear();
    outIndices.clear();

    constexpr int P = kPaddedDim;
    constexpr int C = kCornerDim;
    const float chunkWorld = kChunkCells * kVoxelSize;
    const float originX = key.X * chunkWorld;
    const float originY = key.Y * chunkWorld;
    const float originZ = key.Z * chunkWorld;
    const float inv2h = 1.0f / (2.0f * kVoxelSize);

    const size_t cornerCount = (size_t)C * C * C;
    scratch.CornerReady.assign(cornerCount, 0);
    scratch.CornerNormal.resize(cornerCount);
    scratch.CornerAO.resize(cornerCount);
    scratch.EdgeVertexCache.assign(cornerCount * 3, -1);

    auto pIdx = [&](int gx, int gy, int gz) -> size_t
        {
            return ((size_t)gz * P + (size_t)gy) * P + (size_t)gx;
        };

    auto cIdx = [&](int cx, int cy, int cz) -> size_t
        {
            return ((size_t)cz * C + (size_t)cy) * C + (size_t)cx;
        };

    auto ensureCorner = [&](int cx, int cy, int cz) -> size_t
        {
            size_t ci = cIdx(cx, cy, cz);
            if (!scratch.CornerReady[ci])
            {
                scratch.CornerReady[ci] = 1;
                int gx = cx + 1;
                int gy = cy + 1;
                int gz = cz + 1;
                size_t pi = pIdx(gx, gy, gz);

                float dC = density[pi];
                float dXm = density[pi - 1];
                float dXp = density[pi + 1];
                float dYm = density[pi - P];
                float dYp = density[pi + P];
                float dZm = density[pi - P * P];
                float dZp = density[pi + P * P];

                float nx = (dXp - dXm) * inv2h;
                float ny = (dYp - dYm) * inv2h;
                float nz = (dZp - dZm) * inv2h;
                float len2 = nx * nx + ny * ny + nz * nz;
                XMFLOAT3 nrm(0.0f, 1.0f, 0.0f);
                if (len2 > 1e-10f)
                {
                    float invL = 1.0f / std::sqrt(len2);
                    nrm = XMFLOAT3(nx * invL, ny * invL, nz * invL);
                }
                scratch.CornerNormal[ci] = nrm;

                float avg6 = (dXm + dXp + dYm + dYp + dZm + dZp) * (1.0f / 6.0f);
                float lap = (avg6 - dC) / kVoxelSize;
                float lapAO = ClampF(1.0f + lap * 0.55f, 0.35f, 1.0f);
                float caveDark = 1.0f - 0.35f * ((float)caveFactor[pi] * (1.0f / 255.0f));
                scratch.CornerAO[ci] = lapAO * caveDark;
            }
            return ci;
        };

    const MarchingCubesTables& mc = MarchingCubesTables::Get();

    for (int z = 0; z < kChunkCells; ++z)
    {
        int gz = z + 1;
        for (int y = 0; y < kChunkCells; ++y)
        {
            int gy = y + 1;
            size_t rowBase = ((size_t)gz * P + (size_t)gy) * P + 1;
            for (int x = 0; x < kChunkCells; ++x)
            {
                size_t b = rowBase + (size_t)x;
                float d[8] =
                {
                    density[b],
                    density[b + 1],
                    density[b + 1 + P * P],
                    density[b + P * P],
                    density[b + P],
                    density[b + 1 + P],
                    density[b + 1 + P + P * P],
                    density[b + P + P * P]
                };

                int cubeIndex =
                    ((d[0] < 0.0f) ? 1 : 0) |
                    ((d[1] < 0.0f) ? 2 : 0) |
                    ((d[2] < 0.0f) ? 4 : 0) |
                    ((d[3] < 0.0f) ? 8 : 0) |
                    ((d[4] < 0.0f) ? 16 : 0) |
                    ((d[5] < 0.0f) ? 32 : 0) |
                    ((d[6] < 0.0f) ? 64 : 0) |
                    ((d[7] < 0.0f) ? 128 : 0);

                if (cubeIndex == 0 || cubeIndex == 255)
                    continue;

                uint16_t edgeFlags = mc.EdgeTable[cubeIndex];
                int32_t edgeVerts[12];

                for (int e = 0; e < 12; ++e)
                {
                    if ((edgeFlags & (1u << e)) == 0)
                        continue;

                    int ox = x + MarchingCubesTables::kEdgeOwner[e][0];
                    int oy = y + MarchingCubesTables::kEdgeOwner[e][1];
                    int oz = z + MarchingCubesTables::kEdgeOwner[e][2];
                    int axis = MarchingCubesTables::kEdgeOwner[e][3];

                    size_t cacheSlot = (cIdx(ox, oy, oz) * 3) + (size_t)axis;
                    int32_t cachedIdx = scratch.EdgeVertexCache[cacheSlot];
                    if (cachedIdx >= 0)
                    {
                        edgeVerts[e] = cachedIdx;
                        continue;
                    }

                    int cA = MarchingCubesTables::kEdgeCorners[e][0];
                    int cB = MarchingCubesTables::kEdgeCorners[e][1];
                    float dA = d[cA];
                    float dB = d[cB];
                    float denom = dB - dA;
                    float t = (std::fabs(denom) > 1e-6f) ? ClampF(-dA / denom, 0.0f, 1.0f) : 0.5f;

                    int ax = x + MarchingCubesTables::kCornerOffsets[cA][0];
                    int ay = y + MarchingCubesTables::kCornerOffsets[cA][1];
                    int az = z + MarchingCubesTables::kCornerOffsets[cA][2];
                    int bx = x + MarchingCubesTables::kCornerOffsets[cB][0];
                    int by = y + MarchingCubesTables::kCornerOffsets[cB][1];
                    int bz = z + MarchingCubesTables::kCornerOffsets[cB][2];

                    size_t ciA = ensureCorner(ax, ay, az);
                    size_t ciB = ensureCorner(bx, by, bz);

                    Vertex v;
                    v.Pos.x = originX + LerpF((float)ax, (float)bx, t) * kVoxelSize;
                    v.Pos.y = originY + LerpF((float)ay, (float)by, t) * kVoxelSize;
                    v.Pos.z = originZ + LerpF((float)az, (float)bz, t) * kVoxelSize;

                    const XMFLOAT3& nA = scratch.CornerNormal[ciA];
                    const XMFLOAT3& nB = scratch.CornerNormal[ciB];
                    XMVECTOR nVec = XMVector3Normalize(XMVectorSet(
                        LerpF(nA.x, nB.x, t),
                        LerpF(nA.y, nB.y, t),
                        LerpF(nA.z, nB.z, t), 0.0f));
                    XMStoreFloat3(&v.Normal, nVec);

                    v.TexC = XMFLOAT2(0.0f, 0.0f);
                    v.Tangent = XMFLOAT3(1.0f, 0.0f, 0.0f);

                    float ao = LerpF(scratch.CornerAO[ciA], scratch.CornerAO[ciB], t);
                    float caveA = (float)caveFactor[pIdx(ax + 1, ay + 1, az + 1)] * (1.0f / 255.0f);
                    float caveB = (float)caveFactor[pIdx(bx + 1, by + 1, bz + 1)] * (1.0f / 255.0f);
                    v.Color = XMFLOAT2(ao, LerpF(caveA, caveB, t));

                    int32_t newIdx = (int32_t)outVertices.size();
                    outVertices.push_back(v);
                    scratch.EdgeVertexCache[cacheSlot] = newIdx;
                    edgeVerts[e] = newIdx;
                }

                const auto& tris = mc.TriTable[cubeIndex];
                for (int i = 0; i < 15 && tris[i] != -1; i += 3)
                {
                    outIndices.push_back((uint32_t)edgeVerts[tris[i + 0]]);
                    outIndices.push_back((uint32_t)edgeVerts[tris[i + 1]]);
                    outIndices.push_back((uint32_t)edgeVerts[tris[i + 2]]);
                }
            }
        }
    }
}

VoxelTerrain::ChunkBuildResult VoxelTerrain::BuildChunkCPU(
    const VoxelChunkKey& key,
    uint64_t generation,
    WorkerScratch& scratch) const
{
    ChunkBuildResult res;
    res.Key = key;
    res.Generation = generation;

    if (!PopulateDensityGrid(key, true, scratch, res.Density, res.CaveFactor))
    {
        std::vector<float>().swap(res.Density);
        std::vector<uint8_t>().swap(res.CaveFactor);
        return res;
    }

    ExtractMeshFromDensity(key, res.Density, res.CaveFactor, scratch, res.Vertices, res.Indices);
    if (res.Vertices.empty())
    {
        std::vector<float>().swap(res.Density);
        std::vector<uint8_t>().swap(res.CaveFactor);
    }
    return res;
}

void VoxelTerrain::UploadSingleChunk(
    ID3D12Device* device,
    ID3D12GraphicsCommandList* cmdList,
    ChunkBuildResult&& res,
    UINT64 uploadFence)
{
    auto genIt = mChunkGeneration.find(res.Key);
    if (genIt == mChunkGeneration.end() || genIt->second != res.Generation)
        return;

    std::unique_ptr<VoxelChunk> chunk;
    auto oldIt = mChunks.find(res.Key);
    if (oldIt != mChunks.end())
    {
        chunk = std::move(oldIt->second);
        QueueRelease(std::move(chunk->VB), uploadFence);
        QueueRelease(std::move(chunk->IB), uploadFence);
        mChunks.erase(oldIt);
    }
    else
    {
        chunk = std::make_unique<VoxelChunk>();
        chunk->Key = res.Key;
        const float chunkWorld = kChunkCells * kVoxelSize;
        chunk->Bounds.Center = XMFLOAT3(
            (res.Key.X + 0.5f) * chunkWorld,
            (res.Key.Y + 0.5f) * chunkWorld,
            (res.Key.Z + 0.5f) * chunkWorld);
        chunk->Bounds.Extents = XMFLOAT3(0.5f * chunkWorld, 0.5f * chunkWorld, 0.5f * chunkWorld);
    }

    if (!res.Density.empty())
        chunk->Density = std::move(res.Density);
    if (!res.CaveFactor.empty())
        chunk->CaveFactor = std::move(res.CaveFactor);

    chunk->VertexCount = 0;
    chunk->IndexCount = 0;
    chunk->Empty = true;

    if (!res.Vertices.empty() && !res.Indices.empty())
    {
        const UINT64 vbBytes = (UINT64)res.Vertices.size() * sizeof(Vertex);
        const UINT64 ibBytes = (UINT64)res.Indices.size() * sizeof(uint32_t);

        ComPtr<ID3D12Resource> vbUpload, ibUpload;
        chunk->VB = d3dUtil::CreateDefaultBuffer(device, cmdList, res.Vertices.data(), vbBytes, vbUpload);
        chunk->IB = d3dUtil::CreateDefaultBuffer(device, cmdList, res.Indices.data(), ibBytes, ibUpload);

        chunk->VBV.BufferLocation = chunk->VB->GetGPUVirtualAddress();
        chunk->VBV.StrideInBytes = sizeof(Vertex);
        chunk->VBV.SizeInBytes = (UINT)vbBytes;

        chunk->IBV.BufferLocation = chunk->IB->GetGPUVirtualAddress();
        chunk->IBV.Format = DXGI_FORMAT_R32_UINT;
        chunk->IBV.SizeInBytes = (UINT)ibBytes;

        chunk->VertexCount = (UINT)res.Vertices.size();
        chunk->IndexCount = (UINT)res.Indices.size();
        chunk->Empty = false;

        QueueRelease(std::move(vbUpload), uploadFence);
        QueueRelease(std::move(ibUpload), uploadFence);
    }

    mChunks[res.Key] = std::move(chunk);
}

void VoxelTerrain::WorkerLoop()
{
    WorkerScratch scratch;
    while (true)
    {
        std::pair<VoxelChunkKey, uint64_t> job;
        {
            std::unique_lock<std::mutex> lk(mQueueMutex);
            mQueueCv.wait(lk, [&]() { return mStopWorker || !mPendingJobs.empty(); });
            if (mStopWorker)
                return;
            job = mPendingJobs.front();
            mPendingJobs.pop_front();
        }

        ChunkBuildResult res = BuildChunkCPU(job.first, job.second, scratch);

        {
            std::lock_guard<std::mutex> lk(mQueueMutex);
            mReadyResults.push_back(std::move(res));
        }
    }
}

void VoxelTerrain::Update(const XMFLOAT3& cameraPos, UINT64 completedFence, UINT64 retirementFence, bool freezeStreaming)
{
    PruneReleases(completedFence);

    if (!freezeStreaming)
    {
        const float chunkWorld = kChunkCells * kVoxelSize;
        const int camCX = FastFloor(cameraPos.x / chunkWorld);
        const int camCZ = FastFloor(cameraPos.z / chunkWorld);

        for (auto it = mChunks.begin(); it != mChunks.end(); )
        {
            int dx = std::abs(it->first.X - camCX);
            int dz = std::abs(it->first.Z - camCZ);
            if (dx > kUnloadRadius || dz > kUnloadRadius)
            {
                mChunkGeneration.erase(it->first);
                QueueRelease(std::move(it->second->VB), retirementFence);
                QueueRelease(std::move(it->second->IB), retirementFence);
                it = mChunks.erase(it);
            }
            else
            {
                ++it;
            }
        }

        struct WantedChunk { VoxelChunkKey Key; int DistSq; };
        std::vector<WantedChunk> missing;
        for (int cz = camCZ - kLoadRadius; cz <= camCZ + kLoadRadius; ++cz)
        {
            for (int cx = camCX - kLoadRadius; cx <= camCX + kLoadRadius; ++cx)
            {
                int dx = cx - camCX;
                int dz = cz - camCZ;
                int d2 = dx * dx + dz * dz;
                for (int cy = kMinCY; cy <= kMaxCY; ++cy)
                {
                    VoxelChunkKey k{ cx, cy, cz };
                    if (mChunkGeneration.find(k) == mChunkGeneration.end())
                        missing.push_back({ k, d2 });
                }
            }
        }

        if (!missing.empty())
        {
            std::sort(missing.begin(), missing.end(), [](const WantedChunk& a, const WantedChunk& b)
                {
                    return a.DistSq < b.DistSq;
                });

            {
                std::lock_guard<std::mutex> lk(mQueueMutex);
                for (const auto& w : missing)
                {
                    uint64_t gen = mNextGeneration++;
                    mChunkGeneration[w.Key] = gen;
                    mPendingJobs.emplace_back(w.Key, gen);
                }
            }
            mQueueCv.notify_one();
        }
    }

    mStats.LoadedChunks = (int)mChunks.size();
    mStats.NonEmptyChunks = 0;
    mStats.LoadedTriangles = 0;
    for (const auto& kv : mChunks)
    {
        if (!kv.second->Empty)
        {
            ++mStats.NonEmptyChunks;
            mStats.LoadedTriangles += kv.second->IndexCount / 3;
        }
    }
    {
        std::lock_guard<std::mutex> lk(mQueueMutex);
        mStats.PendingChunks = (int)mPendingJobs.size() + (int)mReadyResults.size();
    }
}

void VoxelTerrain::ProcessUploadQueue(
    ID3D12Device* device,
    ID3D12GraphicsCommandList* cmdList,
    UINT64 uploadFence,
    int maxNormalUploadsPerFrame)
{
    std::vector<ChunkBuildResult> toUpload;
    {
        std::lock_guard<std::mutex> lk(mQueueMutex);
        while (!mPriorityReadyResults.empty())
        {
            toUpload.push_back(std::move(mPriorityReadyResults.front()));
            mPriorityReadyResults.pop_front();
        }
        int count = 0;
        while (!mReadyResults.empty() && count < maxNormalUploadsPerFrame)
        {
            toUpload.push_back(std::move(mReadyResults.front()));
            mReadyResults.pop_front();
            ++count;
        }
    }

    for (auto& res : toUpload)
        UploadSingleChunk(device, cmdList, std::move(res), uploadFence);
}

void VoxelTerrain::SelectVisibleChunks(const BoundingFrustum& frustum, bool frustumCulling)
{
    mVisibleChunks.clear();
    mStats.VisibleChunks = 0;
    mStats.DrawnTriangles = 0;

    for (const auto& kv : mChunks)
    {
        const VoxelChunk* chunk = kv.second.get();
        if (chunk->Empty || chunk->IndexCount == 0)
            continue;

        if (frustumCulling && !frustum.Intersects(chunk->Bounds))
            continue;

        mVisibleChunks.push_back(chunk);
        ++mStats.VisibleChunks;
        mStats.DrawnTriangles += chunk->IndexCount / 3;
    }
}

void VoxelTerrain::DrawVisibleChunks(ID3D12GraphicsCommandList* cmdList) const
{
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (const VoxelChunk* chunk : mVisibleChunks)
    {
        cmdList->IASetVertexBuffers(0, 1, &chunk->VBV);
        cmdList->IASetIndexBuffer(&chunk->IBV);
        cmdList->DrawIndexedInstanced(chunk->IndexCount, 1, 0, 0, 0);
    }
}

void VoxelTerrain::DrawShadowChunks(
    ID3D12GraphicsCommandList* cmdList,
    const XMFLOAT3& cameraPos,
    float maxDist) const
{
    const float maxDistSq = maxDist * maxDist;
    for (const auto& kv : mChunks)
    {
        const VoxelChunk* chunk = kv.second.get();
        if (chunk->Empty || chunk->IndexCount == 0)
            continue;

        float dx = chunk->Bounds.Center.x - cameraPos.x;
        float dz = chunk->Bounds.Center.z - cameraPos.z;
        if (dx * dx + dz * dz > maxDistSq)
            continue;

        cmdList->IASetVertexBuffers(0, 1, &chunk->VBV);
        cmdList->IASetIndexBuffer(&chunk->IBV);
        cmdList->DrawIndexedInstanced(chunk->IndexCount, 1, 0, 0, 0);
    }
}

bool VoxelTerrain::RaycastSurface(
    const XMFLOAT3& origin,
    const XMFLOAT3& dir,
    float maxDistance,
    XMFLOAT3& outHitPos) const
{
    float prevT = 0.0f;
    float prevD = SampleLoadedOrProceduralDensity(origin.x, origin.y, origin.z);
    if (prevD <= 0.0f)
    {
        outHitPos = XMFLOAT3(origin.x + dir.x * 4.0f, origin.y + dir.y * 4.0f, origin.z + dir.z * 4.0f);
        return true;
    }

    const float step = 1.25f;
    for (float t = step; t <= maxDistance; t += step)
    {
        float x = origin.x + dir.x * t;
        float y = origin.y + dir.y * t;
        float z = origin.z + dir.z * t;
        float d = SampleLoadedOrProceduralDensity(x, y, z);
        if (d <= 0.0f)
        {
            float lo = prevT, hi = t;
            for (int it = 0; it < 6; ++it)
            {
                float mid = 0.5f * (lo + hi);
                float md = SampleLoadedOrProceduralDensity(
                    origin.x + dir.x * mid,
                    origin.y + dir.y * mid,
                    origin.z + dir.z * mid);
                if (md <= 0.0f) hi = mid;
                else             lo = mid;
            }
            float hitT = 0.5f * (lo + hi);
            outHitPos = XMFLOAT3(origin.x + dir.x * hitT, origin.y + dir.y * hitT, origin.z + dir.z * hitT);
            return true;
        }
        prevT = t;
    }
    return false;
}

void VoxelTerrain::ApplyBrushEdit(const XMFLOAT3& center, float radius, float strength)
{
    const float chunkWorld = kChunkCells * kVoxelSize;
    const float margin = radius + kVoxelSize * 2.0f;

    int minCX = FastFloor((center.x - margin) / chunkWorld);
    int maxCX = FastFloor((center.x + margin) / chunkWorld);
    int minCY = (std::max)(kMinCY, FastFloor((center.y - margin) / chunkWorld));
    int maxCY = (std::min)(kMaxCY, FastFloor((center.y + margin) / chunkWorld));
    int minCZ = FastFloor((center.z - margin) / chunkWorld);
    int maxCZ = FastFloor((center.z + margin) / chunkWorld);

    VoxelBrushEdit edit{ center, radius, strength };
    std::vector<VoxelChunkKey> affected;

    {
        std::lock_guard<std::mutex> lk(mEditMutex);
        for (int cz = minCZ; cz <= maxCZ; ++cz)
            for (int cy = minCY; cy <= maxCY; ++cy)
                for (int cx = minCX; cx <= maxCX; ++cx)
                {
                    VoxelChunkKey k{ cx, cy, cz };
                    mEditsByChunk[k].push_back(edit);
                    if (mChunks.find(k) != mChunks.end())
                        affected.push_back(k);
                }
    }

    constexpr int P = kPaddedDim;
    const float rSq = radius * radius;
    std::vector<ChunkBuildResult> rebuilt;
    rebuilt.reserve(affected.size());

    for (const VoxelChunkKey& k : affected)
    {
        VoxelChunk* chunk = mChunks[k].get();

        if (chunk->Density.empty())
        {
            PopulateDensityGrid(k, false, mEditScratch, chunk->Density, chunk->CaveFactor);
        }
        else
        {
            const float originX = k.X * chunkWorld;
            const float originY = k.Y * chunkWorld;
            const float originZ = k.Z * chunkWorld;

            int gx0 = ClampI(FastFloor((center.x - radius - originX) / kVoxelSize) + 1, 0, P - 1);
            int gx1 = ClampI(FastFloor((center.x + radius - originX) / kVoxelSize) + 2, 0, P - 1);
            int gy0 = ClampI(FastFloor((center.y - radius - originY) / kVoxelSize) + 1, 0, P - 1);
            int gy1 = ClampI(FastFloor((center.y + radius - originY) / kVoxelSize) + 2, 0, P - 1);
            int gz0 = ClampI(FastFloor((center.z - radius - originZ) / kVoxelSize) + 1, 0, P - 1);
            int gz1 = ClampI(FastFloor((center.z + radius - originZ) / kVoxelSize) + 2, 0, P - 1);

            for (int gz = gz0; gz <= gz1; ++gz)
            {
                float dz = (originZ + (gz - 1) * kVoxelSize) - center.z;
                float dz2 = dz * dz;
                for (int gy = gy0; gy <= gy1; ++gy)
                {
                    float dy = (originY + (gy - 1) * kVoxelSize) - center.y;
                    float dyz2 = dy * dy + dz2;
                    if (dyz2 >= rSq) continue;

                    size_t row = ((size_t)gz * P + (size_t)gy) * P;
                    for (int gx = gx0; gx <= gx1; ++gx)
                    {
                        float dx = (originX + (gx - 1) * kVoxelSize) - center.x;
                        float distSq = dx * dx + dyz2;
                        if (distSq < rSq)
                        {
                            float w = SmoothStep(radius, 0.0f, std::sqrt(distSq));
                            chunk->Density[row + (size_t)gx] += strength * w;
                        }
                    }
                }
            }
        }

        uint64_t gen = mNextGeneration++;
        mChunkGeneration[k] = gen;

        ChunkBuildResult res;
        res.Key = k;
        res.Generation = gen;
        res.HighPriority = true;
        ExtractMeshFromDensity(k, chunk->Density, chunk->CaveFactor, mEditScratch, res.Vertices, res.Indices);
        rebuilt.push_back(std::move(res));
    }

    if (!rebuilt.empty())
    {
        std::lock_guard<std::mutex> lk(mQueueMutex);
        for (auto& r : rebuilt)
            mPriorityReadyResults.push_back(std::move(r));
    }
}

XMFLOAT3 VoxelTerrain::FindSpawnPoint(float& outYaw, float& outPitch) const
{
    float bestScore = -1e30f;
    float bestX = 0.0f, bestZ = 0.0f, bestBaseH = 30.0f;
    float lookTargetX = 40.0f, lookTargetZ = 40.0f, lookTargetH = 80.0f;

    for (int z = -128; z <= 128; z += 16)
    {
        for (int x = -128; x <= 128; x += 16)
        {
            float bh = 0.0f, mt = 0.0f;
            EvaluateColumnBase((float)x, (float)z, bh, mt);
            if (bh < 8.0f || bh > 65.0f) continue;

            for (int dir = 0; dir < 8; ++dir)
            {
                float ang = dir * (XM_2PI / 8.0f);
                float tx = (float)x + std::cos(ang) * 95.0f;
                float tz = (float)z + std::sin(ang) * 95.0f;
                float tbh = 0.0f, tmt = 0.0f;
                EvaluateColumnBase(tx, tz, tbh, tmt);
                float score = (tbh - bh) + tmt * 30.0f;
                if (score > bestScore)
                {
                    bestScore = score;
                    bestX = (float)x;
                    bestZ = (float)z;
                    bestBaseH = bh;
                    lookTargetX = tx;
                    lookTargetZ = tz;
                    lookTargetH = tbh;
                }
            }
        }
    }

    XMFLOAT3 pos(bestX, bestBaseH + 34.0f, bestZ);
    float dx = lookTargetX - pos.x;
    float dy = (lookTargetH * 0.7f) - pos.y;
    float dz = lookTargetZ - pos.z;
    outYaw = std::atan2(dz, dx);
    outPitch = ClampF(std::atan2(dy, std::sqrt(dx * dx + dz * dz)), -0.6f, 0.3f);
    return pos;
}

void VoxelTerrain::QueueRelease(ComPtr<ID3D12Resource> res, UINT64 fence)
{
    if (res)
        mPendingReleases.push_back({ fence, std::move(res) });
}

void VoxelTerrain::PruneReleases(UINT64 completedFence)
{
    mPendingReleases.erase(
        std::remove_if(mPendingReleases.begin(), mPendingReleases.end(),
            [completedFence](const PendingRelease& pr) { return completedFence >= pr.Fence; }),
        mPendingReleases.end());
}