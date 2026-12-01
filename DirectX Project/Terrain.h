#pragma once

#include "d3dUtil.h"
#include "TerrainQuadtree.h"

class Terrain
{
public:
    bool Initialize(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
        const std::string& iniPath,
        ID3D12DescriptorHeap* srvHeap, UINT normalMapSrvSlot, UINT srvDescSize,
        std::string& log);

    void ReleaseUploadBuffers();

    bool IsLoaded() const { return mLoaded; }
    const TerrainQuadtree& Tree() const { return mTree; }
    UINT NormalMapSrvSlot() const { return mNormalMapSlot; }

    void DrawNodes(ID3D12GraphicsCommandList* cmdList,
        const std::vector<const TerrainNode*>& nodes, bool skirts) const;

private:
    void CreateNormalMap(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
        ID3D12DescriptorHeap* srvHeap, UINT slot, UINT srvDescSize);

    TerrainQuadtree mTree;
    bool mLoaded = false;
    UINT mNormalMapSlot = 0;

    Microsoft::WRL::ComPtr<ID3D12Resource> mVB, mVBUpload;
    Microsoft::WRL::ComPtr<ID3D12Resource> mIB, mIBUpload;
    Microsoft::WRL::ComPtr<ID3D12Resource> mNormalMap, mNormalMapUpload;
    D3D12_VERTEX_BUFFER_VIEW mVBV = {};
    D3D12_INDEX_BUFFER_VIEW  mIBV = {};
};
