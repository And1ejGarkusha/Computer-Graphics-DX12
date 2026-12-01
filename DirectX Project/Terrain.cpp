#include "Terrain.h"
#include "FrameResource.h"
#include <cstddef>

using Microsoft::WRL::ComPtr;
using namespace DirectX;

static_assert(sizeof(TerrainVertex) == sizeof(Vertex), "TerrainVertex must match Vertex layout");
static_assert(offsetof(TerrainVertex, Color) == offsetof(Vertex, Color), "TerrainVertex must match Vertex layout");

bool Terrain::Initialize(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
    const std::string& iniPath,
    ID3D12DescriptorHeap* srvHeap, UINT normalMapSrvSlot, UINT srvDescSize,
    std::string& log)
{
    TerrainDesc desc;
    if (!desc.LoadIni(iniPath, log))
        return false;
    if (!mTree.LoadTiles(desc, "", log))
        return false;
    if (!mTree.Build(log))
        return false;

    const auto& verts = mTree.Vertices();
    const UINT64 vbBytes = (UINT64)verts.size() * sizeof(TerrainVertex);
    mVB = d3dUtil::CreateDefaultBuffer(device, cmdList, verts.data(), vbBytes, mVBUpload);
    mVB->SetName(L"Terrain VB (all quadtree nodes)");
    mVBV.BufferLocation = mVB->GetGPUVirtualAddress();
    mVBV.StrideInBytes = sizeof(TerrainVertex);
    mVBV.SizeInBytes = (UINT)vbBytes;

    const auto& inds = mTree.Indices();
    const UINT64 ibBytes = (UINT64)inds.size() * sizeof(uint32_t);
    mIB = d3dUtil::CreateDefaultBuffer(device, cmdList, inds.data(), ibBytes, mIBUpload);
    mIB->SetName(L"Terrain IB (shared patch topology)");
    mIBV.BufferLocation = mIB->GetGPUVirtualAddress();
    mIBV.Format = DXGI_FORMAT_R32_UINT;
    mIBV.SizeInBytes = (UINT)ibBytes;

    CreateNormalMap(device, cmdList, srvHeap, normalMapSrvSlot, srvDescSize);
    mNormalMapSlot = normalMapSrvSlot;

    mLoaded = true;
    return true;
}

void Terrain::ReleaseUploadBuffers()
{
    mVBUpload.Reset();
    mIBUpload.Reset();
    mNormalMapUpload.Reset();
    mTree.FreeCpuMesh();
}

void Terrain::CreateNormalMap(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
    ID3D12DescriptorHeap* srvHeap, UINT slot, UINT srvDescSize)
{
    const int S = mTree.SamplesPerSide();

    std::vector<std::vector<XMFLOAT3>> mipsF;
    std::vector<int> mipSize;
    mipsF.emplace_back((size_t)S * S);
    mipSize.push_back(S);
    for (int r = 0; r < S; ++r)
        for (int c = 0; c < S; ++c)
            mipsF[0][(size_t)r * S + c] = mTree.SampleNormal(c, S - 1 - r);

    while (mipSize.back() > 1)
    {
        const int ps = mipSize.back();
        const int ns = (std::max)(1, ps / 2);
        const auto& prev = mipsF.back();
        std::vector<XMFLOAT3> next((size_t)ns * ns);
        for (int y = 0; y < ns; ++y)
        {
            for (int x = 0; x < ns; ++x)
            {
                XMVECTOR sum = XMVectorZero();
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx)
                    {
                        const int sx = (std::min)(2 * x + dx, ps - 1);
                        const int sy = (std::min)(2 * y + dy, ps - 1);
                        sum = XMVectorAdd(sum, XMLoadFloat3(&prev[(size_t)sy * ps + sx]));
                    }
                XMStoreFloat3(&next[(size_t)y * ns + x], XMVector3Normalize(sum));
            }
        }
        mipsF.push_back(std::move(next));
        mipSize.push_back(ns);
    }
    const UINT mipCount = (UINT)mipsF.size();

    std::vector<std::vector<uint8_t>> mips8(mipCount);
    std::vector<D3D12_SUBRESOURCE_DATA> sub(mipCount);
    for (UINT m = 0; m < mipCount; ++m)
    {
        const int ms = mipSize[m];
        mips8[m].resize((size_t)ms * ms * 4);
        for (size_t i = 0; i < (size_t)ms * ms; ++i)
        {
            const XMFLOAT3& n = mipsF[m][i];
            mips8[m][i * 4 + 0] = (uint8_t)((n.x * 0.5f + 0.5f) * 255.0f + 0.5f);
            mips8[m][i * 4 + 1] = (uint8_t)((n.y * 0.5f + 0.5f) * 255.0f + 0.5f);
            mips8[m][i * 4 + 2] = (uint8_t)((n.z * 0.5f + 0.5f) * 255.0f + 0.5f);
            mips8[m][i * 4 + 3] = 255;
        }
        sub[m].pData = mips8[m].data();
        sub[m].RowPitch = (LONG_PTR)ms * 4;
        sub[m].SlicePitch = sub[m].RowPitch * ms;
    }

    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = (UINT64)S;
    td.Height = (UINT)S;
    td.DepthOrArraySize = 1;
    td.MipLevels = (UINT16)mipCount;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

    CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);
    ThrowIfFailed(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(mNormalMap.GetAddressOf())));
    mNormalMap->SetName(L"Terrain normal map");

    const UINT64 upSize = GetRequiredIntermediateSize(mNormalMap.Get(), 0, mipCount);
    CD3DX12_HEAP_PROPERTIES upHp(D3D12_HEAP_TYPE_UPLOAD);
    auto bufDesc = CD3DX12_RESOURCE_DESC::Buffer(upSize);
    ThrowIfFailed(device->CreateCommittedResource(&upHp, D3D12_HEAP_FLAG_NONE, &bufDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(mNormalMapUpload.GetAddressOf())));

    auto b0 = CD3DX12_RESOURCE_BARRIER::Transition(mNormalMap.Get(),
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    cmdList->ResourceBarrier(1, &b0);
    UpdateSubresources(cmdList, mNormalMap.Get(), mNormalMapUpload.Get(), 0, 0, mipCount, sub.data());
    auto b1 = CD3DX12_RESOURCE_BARRIER::Transition(mNormalMap.Get(),
        D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmdList->ResourceBarrier(1, &b1);

    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MostDetailedMip = 0;
    sv.Texture2D.MipLevels = mipCount;
    CD3DX12_CPU_DESCRIPTOR_HANDLE h(srvHeap->GetCPUDescriptorHandleForHeapStart(), (INT)slot, srvDescSize);
    device->CreateShaderResourceView(mNormalMap.Get(), &sv, h);
}

void Terrain::DrawNodes(ID3D12GraphicsCommandList* cmdList,
    const std::vector<const TerrainNode*>& nodes, bool skirts) const
{
    if (!mLoaded || nodes.empty())
        return;

    cmdList->IASetVertexBuffers(0, 1, &mVBV);
    cmdList->IASetIndexBuffer(&mIBV);
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    const UINT indexCount = skirts ? mTree.TotalIndexCount() : mTree.GridIndexCount();
    for (const TerrainNode* n : nodes)
        cmdList->DrawIndexedInstanced(indexCount, 1, 0, (INT)n->BaseVertex, 0);
}
