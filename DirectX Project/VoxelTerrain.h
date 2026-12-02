#pragma once

#include "d3dUtil.h"
#include "FrameResource.h"
#include <DirectXCollision.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

struct VoxelChunkKey
{
    int X = 0;
    int Y = 0;
    int Z = 0;

    bool operator==(const VoxelChunkKey& rhs) const noexcept
    {
        return X == rhs.X && Y == rhs.Y && Z == rhs.Z;
    }
};

struct VoxelChunkKeyHash
{
    size_t operator()(const VoxelChunkKey& k) const noexcept
    {
        uint64_t h = (uint64_t)(uint32_t)k.X * 73856093ull;
        h ^= (uint64_t)(uint32_t)k.Y * 19349663ull;
        h ^= (uint64_t)(uint32_t)k.Z * 83492791ull;
        return (size_t)h;
    }
};

struct VoxelBrushEdit
{
    DirectX::XMFLOAT3 Center = { 0.0f, 0.0f, 0.0f };
    float Radius = 7.0f;
    float Strength = 16.0f;
};

struct VoxelChunk
{
    VoxelChunkKey Key;
    DirectX::BoundingBox Bounds;
    Microsoft::WRL::ComPtr<ID3D12Resource> VB;
    Microsoft::WRL::ComPtr<ID3D12Resource> IB;
    D3D12_VERTEX_BUFFER_VIEW VBV = {};
    D3D12_INDEX_BUFFER_VIEW  IBV = {};
    UINT IndexCount = 0;
    UINT VertexCount = 0;
    bool Empty = true;

    std::vector<float>   Density;
    std::vector<uint8_t> CaveFactor;
};

struct VoxelTerrainStats
{
    int LoadedChunks = 0;
    int NonEmptyChunks = 0;
    int VisibleChunks = 0;
    int PendingChunks = 0;
    uint64_t LoadedTriangles = 0;
    uint64_t DrawnTriangles = 0;
};

class VoxelTerrain
{
public:
    static constexpr int   kChunkCells = 32;
    static constexpr int   kCornerDim = kChunkCells + 1;
    static constexpr int   kPaddedDim = kChunkCells + 3;
    static constexpr float kVoxelSize = 2.0f;
    static constexpr int   kMinCY = -1;
    static constexpr int   kMaxCY = 2;
    static constexpr int   kInitRadius = 4;
    static constexpr int   kLoadRadius = 7;
    static constexpr int   kUnloadRadius = 9;

    VoxelTerrain() = default;
    ~VoxelTerrain();

    VoxelTerrain(const VoxelTerrain&) = delete;
    VoxelTerrain& operator=(const VoxelTerrain&) = delete;

    void Initialize(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* cmdList,
        ID3D12DescriptorHeap* srvHeap,
        UINT albedoArraySrvSlot,
        UINT normalArraySrvSlot,
        UINT srvDescSize);

    void Shutdown();

    void Update(const DirectX::XMFLOAT3& cameraPos, UINT64 completedFence, UINT64 retirementFence, bool freezeStreaming);

    void ProcessUploadQueue(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* cmdList,
        UINT64 uploadFence,
        int maxNormalUploadsPerFrame = 6);

    void SelectVisibleChunks(const DirectX::BoundingFrustum& frustum, bool frustumCulling);
    void DrawVisibleChunks(ID3D12GraphicsCommandList* cmdList) const;
    void DrawShadowChunks(ID3D12GraphicsCommandList* cmdList, const DirectX::XMFLOAT3& cameraPos, float maxDist) const;

    bool RaycastSurface(
        const DirectX::XMFLOAT3& origin,
        const DirectX::XMFLOAT3& dir,
        float maxDistance,
        DirectX::XMFLOAT3& outHitPos) const;

    void ApplyBrushEdit(const DirectX::XMFLOAT3& center, float radius, float strength);

    DirectX::XMFLOAT3 FindSpawnPoint(float& outYaw, float& outPitch) const;

    UINT AlbedoArraySrvSlot() const { return mAlbedoArraySrvSlot; }
    UINT NormalArraySrvSlot() const { return mNormalArraySrvSlot; }
    const VoxelTerrainStats& Stats() const { return mStats; }

    float SampleDensityWithEdits(float wx, float wy, float wz) const;

private:
    struct ChunkBuildResult
    {
        VoxelChunkKey Key;
        uint64_t Generation = 0;
        bool HighPriority = false;
        std::vector<Vertex> Vertices;
        std::vector<uint32_t> Indices;
        std::vector<float> Density;
        std::vector<uint8_t> CaveFactor;
    };

    struct PendingRelease
    {
        UINT64 Fence = 0;
        Microsoft::WRL::ComPtr<ID3D12Resource> Resource;
    };

    struct WorkerScratch
    {
        std::vector<uint8_t> CornerReady;
        std::vector<DirectX::XMFLOAT3> CornerNormal;
        std::vector<float> CornerAO;
        std::vector<int32_t> EdgeVertexCache;
        std::vector<float> ColBaseH;
        std::vector<float> ColMount;
    };

    void CreateProceduralTextureArrays(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* cmdList,
        ID3D12DescriptorHeap* srvHeap,
        UINT albedoSlot,
        UINT normalSlot,
        UINT srvDescSize);

    bool PopulateDensityGrid(
        const VoxelChunkKey& key,
        bool allowEarlyOut,
        WorkerScratch& scratch,
        std::vector<float>& outDensity,
        std::vector<uint8_t>& outCave) const;

    void ExtractMeshFromDensity(
        const VoxelChunkKey& key,
        const std::vector<float>& density,
        const std::vector<uint8_t>& caveFactor,
        WorkerScratch& scratch,
        std::vector<Vertex>& outVertices,
        std::vector<uint32_t>& outIndices) const;

    ChunkBuildResult BuildChunkCPU(
        const VoxelChunkKey& key,
        uint64_t generation,
        WorkerScratch& scratch) const;

    void UploadSingleChunk(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* cmdList,
        ChunkBuildResult&& res,
        UINT64 uploadFence);

    float SampleLoadedOrProceduralDensity(float wx, float wy, float wz) const;

    void WorkerLoop();
    void QueueRelease(Microsoft::WRL::ComPtr<ID3D12Resource> res, UINT64 fence);
    void PruneReleases(UINT64 completedFence);

    UINT mAlbedoArraySrvSlot = 0;
    UINT mNormalArraySrvSlot = 0;

    Microsoft::WRL::ComPtr<ID3D12Resource> mAlbedoArrayTex;
    Microsoft::WRL::ComPtr<ID3D12Resource> mNormalArrayTex;

    std::unordered_map<VoxelChunkKey, std::unique_ptr<VoxelChunk>, VoxelChunkKeyHash> mChunks;
    std::unordered_map<VoxelChunkKey, uint64_t, VoxelChunkKeyHash> mChunkGeneration;
    std::vector<const VoxelChunk*> mVisibleChunks;

    mutable std::mutex mEditMutex;
    std::unordered_map<VoxelChunkKey, std::vector<VoxelBrushEdit>, VoxelChunkKeyHash> mEditsByChunk;
    WorkerScratch mEditScratch;

    std::mutex mQueueMutex;
    std::condition_variable mQueueCv;
    std::deque<std::pair<VoxelChunkKey, uint64_t>> mPendingJobs;
    std::deque<ChunkBuildResult> mPriorityReadyResults;
    std::deque<ChunkBuildResult> mReadyResults;
    bool mStopWorker = false;
    std::thread mWorkerThread;

    std::vector<PendingRelease> mPendingReleases;
    uint64_t mNextGeneration = 1;
    VoxelTerrainStats mStats;
};