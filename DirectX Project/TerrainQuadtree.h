#pragma once

#include <DirectXMath.h>
#include <DirectXCollision.h>
#include <cstdint>
#include <string>
#include <vector>

struct TerrainVertex
{
    DirectX::XMFLOAT3 Pos;
    DirectX::XMFLOAT3 Normal;
    DirectX::XMFLOAT2 TexC;
    DirectX::XMFLOAT3 Tangent;
    DirectX::XMFLOAT2 Color;
};

struct TerrainDesc
{
    int         TilesPerSide = 4;
    int         TileSize = 257;
    std::string TilePattern = "terrain/tile_x{X}_y{Y}.r16";
    float       CellSize = 2.0f;
    float       HeightScale = 420.0f;
    float       HeightOffset = -60.0f;
    int         PatchQuads = 32;

    bool LoadIni(const std::string& path, std::string& log);
};

struct TerrainNode
{
    int      Level = 0;
    int      X = 0, Z = 0;
    int      Child[4] = { -1, -1, -1, -1 };
    int      Parent = -1;
    uint32_t BaseVertex = 0;
    float    SizeWorld = 0.0f;
    float    MinY = 0.0f;
    float    MaxY = 0.0f;
    float    GeomError = 0.0f;
    float    SkirtDepth = 0.0f;
    DirectX::BoundingBox Bounds;

    bool IsLeaf() const { return Child[0] < 0; }
};

struct TerrainSelectParams
{
    DirectX::XMFLOAT3 CameraPos = { 0, 0, 0 };
    const DirectX::BoundingFrustum* Frustum = nullptr;
    bool  FrustumCulling = true;
    float LodDistanceFactor = 2.0f;
    bool  Skirts = true;
};

struct TerrainSelectStats
{
    int      VisitedNodes = 0;
    int      CulledSubtrees = 0;
    int      SelectedNodes = 0;
    uint64_t Triangles = 0;
    int      PerLevel[16] = {};
};

class TerrainQuadtree
{
public:
    bool LoadTiles(const TerrainDesc& desc, const std::string& baseDir, std::string& log);
    bool LoadFromHeights(const TerrainDesc& desc, int samplesPerSide,
        const std::vector<float>& heights01, std::string& log);

    bool Build(std::string& log);

    void Select(const TerrainSelectParams& p,
        std::vector<const TerrainNode*>& out, TerrainSelectStats& stats) const;

    const TerrainDesc& Desc() const { return mDesc; }
    const std::vector<TerrainNode>& Nodes() const { return mNodes; }
    const std::vector<TerrainVertex>& Vertices() const { return mVertices; }
    const std::vector<uint32_t>& Indices() const { return mIndices; }
    void FreeCpuMesh() { std::vector<TerrainVertex>().swap(mVertices); }

    int  SamplesPerSide() const { return mS; }
    int  NumLevels() const { return mNumLevels; }
    int  VerticesPerNode() const { return mVertsPerNode; }
    uint32_t GridIndexCount() const { return mGridIndexCount; }
    uint32_t TotalIndexCount() const { return (uint32_t)mIndices.size(); }
    uint64_t FullDetailTriangles() const;
    float LevelMaxError(int level) const { return mLevelMaxError[level]; }

    float  Height01(int gx, int gz) const { return mHeights[(size_t)gz * mS + gx]; }
    float  HeightWorld(int gx, int gz) const { return mDesc.HeightOffset + Height01(gx, gz) * mDesc.HeightScale; }
    float  SampleHeightWorld(float x, float z) const;
    DirectX::XMFLOAT3 SampleNormal(int gx, int gz) const;
    float  OriginX() const { return mOriginX; }
    float  OriginZ() const { return mOriginZ; }
    float  SizeWorld() const { return (mS - 1) * mDesc.CellSize; }

    void BuildNormalMapRGBA8(std::vector<uint8_t>& out) const;

    float MeshHeightWorld(const TerrainNode& n, float gx, float gz) const;

private:
    int  NodeIndex(int level, int x, int z) const { return mLevelOffset[level] + z * (1 << level) + x; }
    void ComputeNodeStats(TerrainNode& n) const;
    void BuildNodeMesh(const TerrainNode& n, TerrainVertex* dst) const;
    void BuildSharedIndices();
    void SelectRec(int idx, const TerrainSelectParams& p, bool insideFrustum,
        std::vector<const TerrainNode*>& out, TerrainSelectStats& st) const;

    TerrainDesc mDesc;
    int   mS = 0;
    float mOriginX = 0.0f, mOriginZ = 0.0f;
    std::vector<float> mHeights;
    std::vector<DirectX::XMFLOAT3> mNormals;

    int mNumLevels = 0;
    int mVertsPerNode = 0;
    uint32_t mGridIndexCount = 0;
    std::vector<int>          mLevelOffset;
    std::vector<float>        mLevelMaxError;
    std::vector<TerrainNode>  mNodes;
    std::vector<TerrainVertex> mVertices;
    std::vector<uint32_t>     mIndices;
};
