#include "TerrainQuadtree.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace DirectX;

namespace
{
    bool IsPow2(int v) { return v > 0 && (v & (v - 1)) == 0; }

    int Log2i(int v)
    {
        int r = 0;
        while ((1 << r) < v) ++r;
        return r;
    }

    std::string Trim(const std::string& s)
    {
        size_t b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return std::string();
        size_t e = s.find_last_not_of(" \t\r\n");
        return s.substr(b, e - b + 1);
    }

    void ReplaceAll(std::string& s, const std::string& from, const std::string& to)
    {
        for (size_t pos = s.find(from); pos != std::string::npos; pos = s.find(from, pos + to.size()))
            s.replace(pos, from.size(), to);
    }

    float DistanceToBox(const XMFLOAT3& p, const BoundingBox& b)
    {
        float d2 = 0.0f;
        const float c[3] = { b.Center.x, b.Center.y, b.Center.z };
        const float e[3] = { b.Extents.x, b.Extents.y, b.Extents.z };
        const float q[3] = { p.x, p.y, p.z };
        for (int i = 0; i < 3; ++i)
        {
            float lo = c[i] - e[i], hi = c[i] + e[i];
            float d = 0.0f;
            if (q[i] < lo) d = lo - q[i];
            else if (q[i] > hi) d = q[i] - hi;
            d2 += d * d;
        }
        return std::sqrt(d2);
    }
}

bool TerrainDesc::LoadIni(const std::string& path, std::string& log)
{
    std::ifstream f(path);
    if (!f.is_open())
    {
        log += "[Terrain] cannot open " + path + "\n";
        return false;
    }
    std::string line;
    while (std::getline(f, line))
    {
        size_t cpos = line.find_first_of(";#");
        if (cpos != std::string::npos) line = line.substr(0, cpos);
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = Trim(line.substr(0, eq));
        std::string val = Trim(line.substr(eq + 1));
        if (key.empty() || val.empty()) continue;

        if (key == "tiles_per_side")      TilesPerSide = std::atoi(val.c_str());
        else if (key == "tile_size")      TileSize = std::atoi(val.c_str());
        else if (key == "tile_pattern")   TilePattern = val;
        else if (key == "cell_size")      CellSize = (float)std::atof(val.c_str());
        else if (key == "height_scale")   HeightScale = (float)std::atof(val.c_str());
        else if (key == "height_offset")  HeightOffset = (float)std::atof(val.c_str());
        else if (key == "patch_quads")    PatchQuads = std::atoi(val.c_str());
        else log += "[Terrain] unknown key in ini: " + key + "\n";
    }
    return true;
}

bool TerrainQuadtree::LoadTiles(const TerrainDesc& desc, const std::string& baseDir, std::string& log)
{
    mDesc = desc;
    const int T = desc.TilesPerSide;
    const int TS = desc.TileSize;
    if (!IsPow2(T) || TS < 3 || !IsPow2(TS - 1))
    {
        log += "[Terrain] tiles_per_side must be 2^n and tile_size must be 2^k+1\n";
        return false;
    }

    mS = T * (TS - 1) + 1;
    mHeights.assign((size_t)mS * mS, 0.0f);
    std::vector<uint8_t> written((size_t)mS * mS, 0);

    size_t sharedSamples = 0, mismatched = 0;
    float  maxSeamDiff = 0.0f;
    std::vector<uint8_t> bytes((size_t)TS * TS * 2);

    for (int ty = 0; ty < T; ++ty)
    {
        for (int tx = 0; tx < T; ++tx)
        {
            std::string path = desc.TilePattern;
            ReplaceAll(path, "{X}", std::to_string(tx));
            ReplaceAll(path, "{Y}", std::to_string(ty));
            path = baseDir + path;

            std::ifstream f(path, std::ios::binary | std::ios::ate);
            if (!f.is_open())
            {
                log += "[Terrain] cannot open tile " + path + "\n";
                return false;
            }
            const std::streamoff fileSize = f.tellg();
            if (fileSize != (std::streamoff)bytes.size())
            {
                log += "[Terrain] tile " + path + " has wrong size (expected " +
                    std::to_string(bytes.size()) + " bytes = " + std::to_string(TS) + "^2 x 16 bit)\n";
                return false;
            }
            f.seekg(0);
            f.read(reinterpret_cast<char*>(bytes.data()), (std::streamsize)bytes.size());

            for (int r = 0; r < TS; ++r)
            {
                for (int c = 0; c < TS; ++c)
                {
                    const size_t bi = ((size_t)r * TS + c) * 2;
                    const uint16_t raw = (uint16_t)(bytes[bi] | (bytes[bi + 1] << 8));
                    const float h = raw / 65535.0f;

                    const int row = ty * (TS - 1) + r;
                    const int gx = tx * (TS - 1) + c;
                    const int gz = mS - 1 - row;
                    const size_t gi = (size_t)gz * mS + gx;

                    if (written[gi])
                    {
                        ++sharedSamples;
                        const float diff = std::fabs(mHeights[gi] - h);
                        if (diff > 0.0f)
                        {
                            ++mismatched;
                            maxSeamDiff = (std::max)(maxSeamDiff, diff);
                            mHeights[gi] = 0.5f * (mHeights[gi] + h);
                        }
                    }
                    else
                    {
                        mHeights[gi] = h;
                        written[gi] = 1;
                    }
                }
            }
        }
    }

    char buf[512];
    std::snprintf(buf, sizeof(buf),
        "[Terrain] %dx%d tiles of %dx%d -> heightmap %dx%d; seam samples checked: %zu, mismatched: %zu (max diff %.3f m)\n",
        T, T, TS, TS, mS, mS, sharedSamples, mismatched, maxSeamDiff * desc.HeightScale);
    log += buf;
    return true;
}

bool TerrainQuadtree::LoadFromHeights(const TerrainDesc& desc, int samplesPerSide,
    const std::vector<float>& heights01, std::string& log)
{
    if ((size_t)samplesPerSide * samplesPerSide != heights01.size())
    {
        log += "[Terrain] heights array size mismatch\n";
        return false;
    }
    mDesc = desc;
    mS = samplesPerSide;
    mHeights = heights01;
    return true;
}

bool TerrainQuadtree::Build(std::string& log)
{
    const int N = mS - 1;
    const int P = mDesc.PatchQuads;
    if (N <= 0 || !IsPow2(P) || N % P != 0 || !IsPow2(N / P))
    {
        log += "[Terrain] (samples-1) must be patch_quads * 2^n and patch_quads must be 2^k\n";
        return false;
    }

    mOriginX = -0.5f * N * mDesc.CellSize;
    mOriginZ = -0.5f * N * mDesc.CellSize;

    mNormals.resize((size_t)mS * mS);
    for (int gz = 0; gz < mS; ++gz)
    {
        for (int gx = 0; gx < mS; ++gx)
        {
            const int x0 = (std::max)(gx - 1, 0), x1 = (std::min)(gx + 1, mS - 1);
            const int z0 = (std::max)(gz - 1, 0), z1 = (std::min)(gz + 1, mS - 1);
            const float dhdx = (HeightWorld(x1, gz) - HeightWorld(x0, gz)) / ((x1 - x0) * mDesc.CellSize);
            const float dhdz = (HeightWorld(gx, z1) - HeightWorld(gx, z0)) / ((z1 - z0) * mDesc.CellSize);
            XMVECTOR n = XMVector3Normalize(XMVectorSet(-dhdx, 1.0f, -dhdz, 0.0f));
            XMStoreFloat3(&mNormals[(size_t)gz * mS + gx], n);
        }
    }

    mNumLevels = Log2i(N / P) + 1;
    mLevelOffset.assign(mNumLevels + 1, 0);
    for (int l = 0; l < mNumLevels; ++l)
        mLevelOffset[l + 1] = mLevelOffset[l] + (1 << l) * (1 << l);

    mNodes.assign(mLevelOffset[mNumLevels], TerrainNode());
    for (int l = 0; l < mNumLevels; ++l)
    {
        const int cnt = 1 << l;
        for (int z = 0; z < cnt; ++z)
        {
            for (int x = 0; x < cnt; ++x)
            {
                TerrainNode& n = mNodes[NodeIndex(l, x, z)];
                n.Level = l;
                n.X = x;
                n.Z = z;
                n.SizeWorld = (N >> l) * mDesc.CellSize;
                if (l > 0)
                    n.Parent = NodeIndex(l - 1, x / 2, z / 2);
                if (l + 1 < mNumLevels)
                {
                    n.Child[0] = NodeIndex(l + 1, 2 * x, 2 * z);
                    n.Child[1] = NodeIndex(l + 1, 2 * x + 1, 2 * z);
                    n.Child[2] = NodeIndex(l + 1, 2 * x, 2 * z + 1);
                    n.Child[3] = NodeIndex(l + 1, 2 * x + 1, 2 * z + 1);
                }
                ComputeNodeStats(n);
            }
        }
    }

    mLevelMaxError.assign(mNumLevels, 0.0f);
    for (const TerrainNode& n : mNodes)
        mLevelMaxError[n.Level] = (std::max)(mLevelMaxError[n.Level], n.GeomError);

    for (TerrainNode& n : mNodes)
    {
        float e = 0.0f;
        for (int k = (std::max)(0, n.Level - 2); k <= n.Level; ++k)
            e = (std::max)(e, mLevelMaxError[k]);
        n.SkirtDepth = e + mDesc.CellSize;

        const float x0 = mOriginX + n.X * n.SizeWorld;
        const float z0 = mOriginZ + n.Z * n.SizeWorld;
        const float yMin = n.MinY - n.SkirtDepth;
        n.Bounds.Center = XMFLOAT3(x0 + 0.5f * n.SizeWorld, 0.5f * (yMin + n.MaxY), z0 + 0.5f * n.SizeWorld);
        n.Bounds.Extents = XMFLOAT3(0.5f * n.SizeWorld, (std::max)(0.5f * (n.MaxY - yMin), 0.01f), 0.5f * n.SizeWorld);
    }

    mVertsPerNode = (P + 1) * (P + 1) + 4 * (P + 1);
    mVertices.resize(mNodes.size() * (size_t)mVertsPerNode);
    for (size_t i = 0; i < mNodes.size(); ++i)
    {
        mNodes[i].BaseVertex = (uint32_t)(i * mVertsPerNode);
        BuildNodeMesh(mNodes[i], &mVertices[mNodes[i].BaseVertex]);
    }
    BuildSharedIndices();

    char buf[512];
    std::snprintf(buf, sizeof(buf),
        "[Terrain] quadtree: %d levels, %zu nodes, patch %dx%d quads, %d verts/node, VB %.1f MB\n",
        mNumLevels, mNodes.size(), P, P, mVertsPerNode,
        mVertices.size() * sizeof(TerrainVertex) / (1024.0 * 1024.0));
    log += buf;
    for (int l = 0; l < mNumLevels; ++l)
    {
        std::snprintf(buf, sizeof(buf), "[Terrain]   level %d: node %.0f m, step %d samples, max error %.2f m, skirt %.2f m\n",
            l, (N >> l) * mDesc.CellSize, (N >> l) / P, mLevelMaxError[l], mNodes[mLevelOffset[l]].SkirtDepth);
        log += buf;
    }
    return true;
}

float TerrainQuadtree::MeshHeightWorld(const TerrainNode& n, float gx, float gz) const
{
    const int N = mS - 1;
    const int P = mDesc.PatchQuads;
    const int size = N >> n.Level;
    const int s = size / P;
    const int x0 = n.X * size, z0 = n.Z * size;

    const float u = (gx - x0) / s, v = (gz - z0) / s;
    const int j = (std::min)((std::max)((int)std::floor(u), 0), P - 1);
    const int i = (std::min)((std::max)((int)std::floor(v), 0), P - 1);
    const float fx = u - j, fz = v - i;

    const float a = HeightWorld(x0 + j * s, z0 + i * s);
    const float b = HeightWorld(x0 + (j + 1) * s, z0 + i * s);
    const float c = HeightWorld(x0 + j * s, z0 + (i + 1) * s);
    const float d = HeightWorld(x0 + (j + 1) * s, z0 + (i + 1) * s);
    
    if (fx >= fz) return a + fx * (b - a) + fz * (d - b);
    return a + fz * (c - a) + fx * (d - c);
}

void TerrainQuadtree::ComputeNodeStats(TerrainNode& n) const
{
    const int N = mS - 1;
    const int size = N >> n.Level;
    const int x0 = n.X * size, z0 = n.Z * size;
    const bool isFullRes = (size / mDesc.PatchQuads) == 1;

    float mn = 1e30f, mx = -1e30f, err = 0.0f;
    for (int gz = z0; gz <= z0 + size; ++gz)
    {
        for (int gx = x0; gx <= x0 + size; ++gx)
        {
            const float h = HeightWorld(gx, gz);
            mn = (std::min)(mn, h);
            mx = (std::max)(mx, h);
            if (!isFullRes)
                err = (std::max)(err, std::fabs(h - MeshHeightWorld(n, (float)gx, (float)gz)));
        }
    }
    n.MinY = mn;
    n.MaxY = mx;
    n.GeomError = err;
}

void TerrainQuadtree::BuildNodeMesh(const TerrainNode& n, TerrainVertex* dst) const
{
    const int N = mS - 1;
    const int P = mDesc.PatchQuads;
    const int size = N >> n.Level;
    const int s = size / P;
    const int x0 = n.X * size, z0 = n.Z * size;

    for (int i = 0; i <= P; ++i)
    {
        for (int j = 0; j <= P; ++j)
        {
            const int gx = x0 + j * s, gz = z0 + i * s;
            TerrainVertex& v = dst[i * (P + 1) + j];
            v.Pos = XMFLOAT3(mOriginX + gx * mDesc.CellSize, HeightWorld(gx, gz), mOriginZ + gz * mDesc.CellSize);
            v.Normal = mNormals[(size_t)gz * mS + gx];
            v.TexC = XMFLOAT2((gx + 0.5f) / mS, ((mS - 1 - gz) + 0.5f) / mS);
            v.Tangent = XMFLOAT3(1.0f, 0.0f, 0.0f);
            v.Color = XMFLOAT2((float)n.Level, Height01(gx, gz));
        }
    }

    const int G = (P + 1) * (P + 1);
    for (int e = 0; e < 4; ++e)
    {
        for (int k = 0; k <= P; ++k)
        {
            int top = 0;
            switch (e)
            {
            case 0: top = k; break;
            case 1: top = P * (P + 1) + k; break;
            case 2: top = k * (P + 1); break;
            default: top = k * (P + 1) + P; break;
            }
            TerrainVertex v = dst[top];
            v.Pos.y -= n.SkirtDepth;
            dst[G + e * (P + 1) + k] = v;
        }
    }
}

void TerrainQuadtree::BuildSharedIndices()
{
    const int P = mDesc.PatchQuads;
    const int W = P + 1;
    mIndices.clear();
    mIndices.reserve((size_t)P * P * 6 + 4 * (size_t)P * 12);

    for (int i = 0; i < P; ++i)
    {
        for (int j = 0; j < P; ++j)
        {
            const uint32_t a = i * W + j;
            const uint32_t b = a + 1;
            const uint32_t c = a + W;
            const uint32_t d = c + 1;
            
            mIndices.push_back(a); mIndices.push_back(d); mIndices.push_back(b);
            mIndices.push_back(a); mIndices.push_back(c); mIndices.push_back(d);
        }
    }
    mGridIndexCount = (uint32_t)mIndices.size();

    const uint32_t G = W * W;
    for (int e = 0; e < 4; ++e)
    {
        for (int k = 0; k < P; ++k)
        {
            uint32_t t0, t1;
            switch (e)
            {
            case 0: t0 = k;               t1 = k + 1;               break;
            case 1: t0 = P * W + k;       t1 = P * W + k + 1;       break;
            case 2: t0 = k * W;           t1 = (k + 1) * W;         break;
            default: t0 = k * W + P;      t1 = (k + 1) * W + P;     break;
            }
            const uint32_t s0 = G + e * W + k, s1 = s0 + 1;
            const uint32_t q[12] = { t0, t1, s1,  t0, s1, s0,
                                     t0, s1, t1,  t0, s0, s1 };
            mIndices.insert(mIndices.end(), q, q + 12);
        }
    }
}

uint64_t TerrainQuadtree::FullDetailTriangles() const
{
    const uint64_t leaves = (uint64_t)1 << (2 * (mNumLevels - 1));
    return leaves * mDesc.PatchQuads * mDesc.PatchQuads * 2;
}

void TerrainQuadtree::Select(const TerrainSelectParams& p,
    std::vector<const TerrainNode*>& out, TerrainSelectStats& stats) const
{
    out.clear();
    stats = TerrainSelectStats();
    if (mNodes.empty()) return;
    const bool cullingActive = p.FrustumCulling && p.Frustum != nullptr;
    SelectRec(0, p, !cullingActive, out, stats);
}

void TerrainQuadtree::SelectRec(int idx, const TerrainSelectParams& p, bool insideFrustum,
    std::vector<const TerrainNode*>& out, TerrainSelectStats& st) const
{
    const TerrainNode& n = mNodes[idx];
    ++st.VisitedNodes;

    if (!insideFrustum)
    {
        const ContainmentType ct = p.Frustum->Contains(n.Bounds);
        if (ct == DISJOINT)
        {
            ++st.CulledSubtrees;
            return;
        }
        if (ct == CONTAINS)
            insideFrustum = true;
    }

    if (!n.IsLeaf() && DistanceToBox(p.CameraPos, n.Bounds) < p.LodDistanceFactor * n.SizeWorld)
    {
        for (int c = 0; c < 4; ++c)
            SelectRec(n.Child[c], p, insideFrustum, out, st);
        return;
    }

    out.push_back(&n);
    ++st.SelectedNodes;
    if (n.Level < 16) ++st.PerLevel[n.Level];
    const uint64_t P = (uint64_t)mDesc.PatchQuads;
    st.Triangles += P * P * 2 + (p.Skirts ? 16 * P : 0);
}

float TerrainQuadtree::SampleHeightWorld(float x, float z) const
{
    float fx = (x - mOriginX) / mDesc.CellSize;
    float fz = (z - mOriginZ) / mDesc.CellSize;
    fx = (std::min)((std::max)(fx, 0.0f), (float)(mS - 1));
    fz = (std::min)((std::max)(fz, 0.0f), (float)(mS - 1));
    const int x0 = (std::min)((int)fx, mS - 2), z0 = (std::min)((int)fz, mS - 2);
    const float tx = fx - x0, tz = fz - z0;
    const float h0 = HeightWorld(x0, z0) * (1 - tx) + HeightWorld(x0 + 1, z0) * tx;
    const float h1 = HeightWorld(x0, z0 + 1) * (1 - tx) + HeightWorld(x0 + 1, z0 + 1) * tx;
    return h0 * (1 - tz) + h1 * tz;
}

XMFLOAT3 TerrainQuadtree::SampleNormal(int gx, int gz) const
{
    return mNormals[(size_t)gz * mS + gx];
}

void TerrainQuadtree::BuildNormalMapRGBA8(std::vector<uint8_t>& out) const
{
    out.resize((size_t)mS * mS * 4);
    for (int r = 0; r < mS; ++r)
    {
        const int gz = mS - 1 - r;
        for (int gx = 0; gx < mS; ++gx)
        {
            const XMFLOAT3& n = mNormals[(size_t)gz * mS + gx];
            uint8_t* px = &out[((size_t)r * mS + gx) * 4];
            px[0] = (uint8_t)std::lround((n.x * 0.5f + 0.5f) * 255.0f);
            px[1] = (uint8_t)std::lround((n.y * 0.5f + 0.5f) * 255.0f);
            px[2] = (uint8_t)std::lround((n.z * 0.5f + 0.5f) * 255.0f);
            px[3] = 255;
        }
    }
}
