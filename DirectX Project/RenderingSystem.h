#pragma once
#include "d3dUtil.h"
#include "d3dx12.h"
#include "FrameResource.h"
#include "GBuffer.h"
#include <array>

class RenderingSystem
{
public:
    void Initialize(ID3D12Device* device,
        DXGI_FORMAT            backBufferFormat,
        DXGI_FORMAT            depthStencilFormat,
        UINT                   width,
        UINT                   height,
        UINT                   rtvDescSize,
        UINT                   cbvSrvDescSize,
        ID3D12DescriptorHeap* srvHeap,
        UINT                   gbufferSrvBaseSlot,
        ID3D12RootSignature* geometryRootSig);

    void OnResize(ID3D12Device* device,
        UINT                   width,
        UINT                   height,
        ID3D12DescriptorHeap* srvHeap,
        UINT                   gbufferSrvBaseSlot);

    void BeginGeometryPass(ID3D12GraphicsCommandList* cmdList,
        D3D12_CPU_DESCRIPTOR_HANDLE dsv,
        const D3D12_VIEWPORT& viewport,
        const D3D12_RECT& scissor);

    void EndGeometryPass(ID3D12GraphicsCommandList* cmdList);

    void BeginLightingPass(ID3D12GraphicsCommandList* cmdList,
        D3D12_CPU_DESCRIPTOR_HANDLE backBufferRTV,
        D3D12_CPU_DESCRIPTOR_HANDLE dsv,
        const D3D12_VIEWPORT& viewport,
        const D3D12_RECT& scissor);

    void DrawLightingPass(
        ID3D12GraphicsCommandList* cmdList,
        ID3D12DescriptorHeap* srvHeap,
        D3D12_GPU_VIRTUAL_ADDRESS   passCBAddress,
        D3D12_GPU_DESCRIPTOR_HANDLE depthSRV,
        D3D12_GPU_DESCRIPTOR_HANDLE shadowSRV,
        D3D12_GPU_DESCRIPTOR_HANDLE irradianceSRV,
        D3D12_GPU_DESCRIPTOR_HANDLE prefilterSRV,
        D3D12_GPU_DESCRIPTOR_HANDLE brdfLutSRV,
        D3D12_GPU_DESCRIPTOR_HANDLE spotLightBufSRV);

    void ToggleWireframe() { mWireframeMode = !mWireframeMode; }
    bool IsWireframe()     const { return mWireframeMode; }

    ID3D12RootSignature* GetLightingRootSig()  const { return mLightingRootSig.Get(); }
    ID3D12PipelineState* GetGeometryPSO()      const { return mGeometryPSO.Get(); }
    ID3D12PipelineState* GetGeometryLOD1PSO()  const { return mGeometryLOD1PSO.Get(); }
    ID3D12PipelineState* GetBillboardPSO()     const { return mBillboardPSO.Get(); }
    ID3D12PipelineState* GetLightingPSO()      const { return mLightingPSO.Get(); }
    ID3D12PipelineState* GetTerrainPSO()       const { return mWireframeMode ? mTerrainWireframePSO.Get() : mTerrainPSO.Get(); }
    ID3D12PipelineState* GetVoxelTerrainPSO()  const { return mWireframeMode ? mVoxelTerrainWireframePSO.Get() : mVoxelTerrainPSO.Get(); }
    const GBuffer& GetGBuffer()                const { return mGBuffer; }

private:
    void BuildRtvHeap(ID3D12Device* device);
    void BuildLightingRootSignature(ID3D12Device* device);
    void BuildPSOs(ID3D12Device* device,
        DXGI_FORMAT            backBufferFormat,
        DXGI_FORMAT            depthStencilFormat,
        ID3D12RootSignature* geometryRootSig);

    GBuffer  mGBuffer;

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> mGBufferRtvHeap;
    Microsoft::WRL::ComPtr<ID3D12RootSignature>  mLightingRootSig;

    Microsoft::WRL::ComPtr<ID3D12PipelineState>  mGeometryPSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>  mGeometryWireframePSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>  mGeometryLOD1PSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>  mBillboardPSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>  mLightingPSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>  mTerrainPSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>  mTerrainWireframePSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>  mVoxelTerrainPSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>  mVoxelTerrainWireframePSO;

    bool mWireframeMode = false;

    UINT mRtvDescSize = 0;
    UINT mSrvDescSize = 0;
    UINT mSrvBaseSlot = 0;

    std::vector<D3D12_INPUT_ELEMENT_DESC> mGeometryInputLayout;
};