#pragma once

#include "d3dUtil.h"
#include "d3dx12.h"
#include <algorithm>

class TAAPass
{
public:
    static const DXGI_FORMAT ColorFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

    void Initialize(
        ID3D12Device* device,
        DXGI_FORMAT backBufferFormat,
        UINT width,
        UINT height,
        ID3D12DescriptorHeap* srvHeap,
        UINT sceneColorSrvSlot,
        UINT history0SrvSlot,
        UINT history1SrvSlot,
        UINT srvDescSize)
    {
        mBackBufferFormat = backBufferFormat;
        mSrvDescSize = srvDescSize;

        BuildRtvHeap(device);
        BuildRootSignatures(device);
        BuildPSOs(device, backBufferFormat);

        CreateResources(device, width, height, srvHeap,
            sceneColorSrvSlot, history0SrvSlot, history1SrvSlot);
    }

    void OnResize(
        ID3D12Device* device,
        UINT width,
        UINT height,
        ID3D12DescriptorHeap* srvHeap,
        UINT sceneColorSrvSlot,
        UINT history0SrvSlot,
        UINT history1SrvSlot)
    {
        mSceneColorTex.Reset();
        mHistoryTex[0].Reset();
        mHistoryTex[1].Reset();

        CreateResources(device, width, height, srvHeap,
            sceneColorSrvSlot, history0SrvSlot, history1SrvSlot);
    }

    void BeginSceneColorPass(ID3D12GraphicsCommandList* cmdList)
    {
        auto b = CD3DX12_RESOURCE_BARRIER::Transition(
            mSceneColorTex.Get(),
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmdList->ResourceBarrier(1, &b);
    }

    void EndSceneColorPass(ID3D12GraphicsCommandList* cmdList)
    {
        auto b = CD3DX12_RESOURCE_BARRIER::Transition(
            mSceneColorTex.Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmdList->ResourceBarrier(1, &b);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE GetSceneColorRTV() const { return mSceneColorRTV; }
    D3D12_GPU_DESCRIPTOR_HANDLE GetSceneColorSRV() const { return mSceneColorSRV; }

    D3D12_GPU_DESCRIPTOR_HANDLE ExecuteTAA(
        ID3D12GraphicsCommandList* cmdList,
        ID3D12DescriptorHeap* srvHeap,
        const D3D12_VIEWPORT& viewport,
        const D3D12_RECT& scissor,
        D3D12_GPU_VIRTUAL_ADDRESS passCBAddress,
        D3D12_GPU_DESCRIPTOR_HANDLE velocitySRV,
        D3D12_GPU_DESCRIPTOR_HANDLE depthSRV)
    {
        const int readIdx = mHistoryIndex;
        const int writeIdx = 1 - mHistoryIndex;

        auto toRT = CD3DX12_RESOURCE_BARRIER::Transition(
            mHistoryTex[writeIdx].Get(),
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmdList->ResourceBarrier(1, &toRT);

        cmdList->RSSetViewports(1, &viewport);
        cmdList->RSSetScissorRects(1, &scissor);
        cmdList->OMSetRenderTargets(1, &mHistoryRTV[writeIdx], FALSE, nullptr);

        ID3D12DescriptorHeap* heaps[] = { srvHeap };
        cmdList->SetDescriptorHeaps(1, heaps);

        cmdList->SetPipelineState(mTAAPSO.Get());
        cmdList->SetGraphicsRootSignature(mTAARootSig.Get());

        cmdList->SetGraphicsRootDescriptorTable(0, mSceneColorSRV);
        cmdList->SetGraphicsRootDescriptorTable(1, mHistorySRV[readIdx]);
        cmdList->SetGraphicsRootDescriptorTable(2, velocitySRV);
        cmdList->SetGraphicsRootDescriptorTable(3, depthSRV);
        cmdList->SetGraphicsRootConstantBufferView(4, passCBAddress);

        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->IASetVertexBuffers(0, 0, nullptr);
        cmdList->IASetIndexBuffer(nullptr);
        cmdList->DrawInstanced(3, 1, 0, 0);

        auto toSRV = CD3DX12_RESOURCE_BARRIER::Transition(
            mHistoryTex[writeIdx].Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmdList->ResourceBarrier(1, &toSRV);

        mHistoryIndex = writeIdx;
        return mHistorySRV[writeIdx];
    }

    void ExecutePostProcess(
        ID3D12GraphicsCommandList* cmdList,
        ID3D12DescriptorHeap* srvHeap,
        D3D12_CPU_DESCRIPTOR_HANDLE backBufferRTV,
        const D3D12_VIEWPORT& viewport,
        const D3D12_RECT& scissor,
        D3D12_GPU_DESCRIPTOR_HANDLE inputColorSRV,
        D3D12_GPU_DESCRIPTOR_HANDLE depthSRV,
        D3D12_GPU_DESCRIPTOR_HANDLE velocitySRV,
        D3D12_GPU_VIRTUAL_ADDRESS passCBAddress)
    {
        cmdList->RSSetViewports(1, &viewport);
        cmdList->RSSetScissorRects(1, &scissor);
        cmdList->OMSetRenderTargets(1, &backBufferRTV, FALSE, nullptr);

        ID3D12DescriptorHeap* heaps[] = { srvHeap };
        cmdList->SetDescriptorHeaps(1, heaps);

        cmdList->SetPipelineState(mPostProcessPSO.Get());
        cmdList->SetGraphicsRootSignature(mPostProcessRootSig.Get());

        cmdList->SetGraphicsRootDescriptorTable(0, inputColorSRV);
        cmdList->SetGraphicsRootDescriptorTable(1, depthSRV);
        cmdList->SetGraphicsRootDescriptorTable(2, velocitySRV);
        cmdList->SetGraphicsRootConstantBufferView(3, passCBAddress);

        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->IASetVertexBuffers(0, 0, nullptr);
        cmdList->IASetIndexBuffer(nullptr);
        cmdList->DrawInstanced(3, 1, 0, 0);
    }

private:
    void BuildRtvHeap(ID3D12Device* device)
    {
        D3D12_DESCRIPTOR_HEAP_DESC desc = {};
        desc.NumDescriptors = 3;
        desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        ThrowIfFailed(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(mRtvHeap.GetAddressOf())));
        mRtvHeap->SetName(L"TAA & SceneColor RTV Heap");

        mRtvDescSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    }

    void CreateResources(
        ID3D12Device* device,
        UINT width,
        UINT height,
        ID3D12DescriptorHeap* srvHeap,
        UINT sceneColorSrvSlot,
        UINT history0SrvSlot,
        UINT history1SrvSlot)
    {
        const UINT safeW = (std::max)(1u, width);
        const UINT safeH = (std::max)(1u, height);

        auto createTex = [&](const wchar_t* name, Microsoft::WRL::ComPtr<ID3D12Resource>& res)
            {
                D3D12_RESOURCE_DESC desc = {};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                desc.Width = safeW;
                desc.Height = safeH;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = 1;
                desc.Format = ColorFormat;
                desc.SampleDesc.Count = 1;
                desc.SampleDesc.Quality = 0;
                desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

                D3D12_CLEAR_VALUE cv = {};
                cv.Format = ColorFormat;
                cv.Color[0] = cv.Color[1] = cv.Color[2] = cv.Color[3] = 0.0f;

                CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);
                ThrowIfFailed(device->CreateCommittedResource(
                    &hp, D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv,
                    IID_PPV_ARGS(res.GetAddressOf())));
                res->SetName(name);
            };

        createTex(L"SceneColorHDR", mSceneColorTex);
        createTex(L"TAAHistory0", mHistoryTex[0]);
        createTex(L"TAAHistory1", mHistoryTex[1]);

        CD3DX12_CPU_DESCRIPTOR_HANDLE rtvStart(mRtvHeap->GetCPUDescriptorHandleForHeapStart());
        mSceneColorRTV = CD3DX12_CPU_DESCRIPTOR_HANDLE(rtvStart, 0, mRtvDescSize);
        mHistoryRTV[0] = CD3DX12_CPU_DESCRIPTOR_HANDLE(rtvStart, 1, mRtvDescSize);
        mHistoryRTV[1] = CD3DX12_CPU_DESCRIPTOR_HANDLE(rtvStart, 2, mRtvDescSize);

        auto makeRTV = [&](ID3D12Resource* res, D3D12_CPU_DESCRIPTOR_HANDLE h)
            {
                D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
                rtvDesc.Format = ColorFormat;
                rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                device->CreateRenderTargetView(res, &rtvDesc, h);
            };

        makeRTV(mSceneColorTex.Get(), mSceneColorRTV);
        makeRTV(mHistoryTex[0].Get(), mHistoryRTV[0]);
        makeRTV(mHistoryTex[1].Get(), mHistoryRTV[1]);

        CD3DX12_CPU_DESCRIPTOR_HANDLE srvCpuStart(srvHeap->GetCPUDescriptorHandleForHeapStart());
        CD3DX12_GPU_DESCRIPTOR_HANDLE srvGpuStart(srvHeap->GetGPUDescriptorHandleForHeapStart());

        auto makeSRV = [&](ID3D12Resource* res, UINT slot, CD3DX12_GPU_DESCRIPTOR_HANDLE& outGpu)
            {
                D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
                srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srvDesc.Format = ColorFormat;
                srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srvDesc.Texture2D.MipLevels = 1;

                CD3DX12_CPU_DESCRIPTOR_HANDLE cpuH(srvCpuStart, (INT)slot, mSrvDescSize);
                device->CreateShaderResourceView(res, &srvDesc, cpuH);
                outGpu = CD3DX12_GPU_DESCRIPTOR_HANDLE(srvGpuStart, (INT)slot, mSrvDescSize);
            };

        makeSRV(mSceneColorTex.Get(), sceneColorSrvSlot, mSceneColorSRV);
        makeSRV(mHistoryTex[0].Get(), history0SrvSlot, mHistorySRV[0]);
        makeSRV(mHistoryTex[1].Get(), history1SrvSlot, mHistorySRV[1]);

        mHistoryIndex = 0;
    }

    void BuildRootSignatures(ID3D12Device* device)
    {
        CD3DX12_STATIC_SAMPLER_DESC pointClamp(
            0, D3D12_FILTER_MIN_MAG_MIP_POINT,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP);

        CD3DX12_STATIC_SAMPLER_DESC linearClamp(
            1, D3D12_FILTER_MIN_MAG_MIP_LINEAR,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP);

        CD3DX12_STATIC_SAMPLER_DESC samplers[2] = { pointClamp, linearClamp };

        {
            CD3DX12_DESCRIPTOR_RANGE rCurr, rHist, rVel, rDepth;
            rCurr.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);
            rHist.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1);
            rVel.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2);
            rDepth.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 3);

            CD3DX12_ROOT_PARAMETER params[5];
            params[0].InitAsDescriptorTable(1, &rCurr, D3D12_SHADER_VISIBILITY_PIXEL);
            params[1].InitAsDescriptorTable(1, &rHist, D3D12_SHADER_VISIBILITY_PIXEL);
            params[2].InitAsDescriptorTable(1, &rVel, D3D12_SHADER_VISIBILITY_PIXEL);
            params[3].InitAsDescriptorTable(1, &rDepth, D3D12_SHADER_VISIBILITY_PIXEL);
            params[4].InitAsConstantBufferView(0);

            CD3DX12_ROOT_SIGNATURE_DESC sigDesc(_countof(params), params, _countof(samplers), samplers,
                D3D12_ROOT_SIGNATURE_FLAG_NONE);

            Microsoft::WRL::ComPtr<ID3DBlob> serialized, error;
            HRESULT hr = D3D12SerializeRootSignature(&sigDesc, D3D_ROOT_SIGNATURE_VERSION_1,
                serialized.GetAddressOf(), error.GetAddressOf());
            if (error) OutputDebugStringA((char*)error->GetBufferPointer());
            ThrowIfFailed(hr);
            ThrowIfFailed(device->CreateRootSignature(0, serialized->GetBufferPointer(),
                serialized->GetBufferSize(), IID_PPV_ARGS(mTAARootSig.GetAddressOf())));
            mTAARootSig->SetName(L"TAA Root Signature");
        }

        {
            CD3DX12_DESCRIPTOR_RANGE rColor, rDepth, rVel;
            rColor.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);
            rDepth.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1);
            rVel.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2);

            CD3DX12_ROOT_PARAMETER params[4];
            params[0].InitAsDescriptorTable(1, &rColor, D3D12_SHADER_VISIBILITY_PIXEL);
            params[1].InitAsDescriptorTable(1, &rDepth, D3D12_SHADER_VISIBILITY_PIXEL);
            params[2].InitAsDescriptorTable(1, &rVel, D3D12_SHADER_VISIBILITY_PIXEL);
            params[3].InitAsConstantBufferView(0);

            CD3DX12_ROOT_SIGNATURE_DESC sigDesc(_countof(params), params, _countof(samplers), samplers,
                D3D12_ROOT_SIGNATURE_FLAG_NONE);

            Microsoft::WRL::ComPtr<ID3DBlob> serialized, error;
            HRESULT hr = D3D12SerializeRootSignature(&sigDesc, D3D_ROOT_SIGNATURE_VERSION_1,
                serialized.GetAddressOf(), error.GetAddressOf());
            if (error) OutputDebugStringA((char*)error->GetBufferPointer());
            ThrowIfFailed(hr);
            ThrowIfFailed(device->CreateRootSignature(0, serialized->GetBufferPointer(),
                serialized->GetBufferSize(), IID_PPV_ARGS(mPostProcessRootSig.GetAddressOf())));
            mPostProcessRootSig->SetName(L"PostProcess Root Signature");
        }
    }

    void BuildPSOs(ID3D12Device* device, DXGI_FORMAT backBufferFormat)
    {
        D3D12_DEPTH_STENCIL_DESC noDepth = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        noDepth.DepthEnable = FALSE;
        noDepth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;

        {
            auto vs = d3dUtil::CompileShader(L"Shaders\\TAA.hlsl", nullptr, "VS", "vs_5_0");
            auto ps = d3dUtil::CompileShader(L"Shaders\\TAA.hlsl", nullptr, "PS", "ps_5_0");

            D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
            desc.pRootSignature = mTAARootSig.Get();
            desc.VS = { reinterpret_cast<BYTE*>(vs->GetBufferPointer()), vs->GetBufferSize() };
            desc.PS = { reinterpret_cast<BYTE*>(ps->GetBufferPointer()), ps->GetBufferSize() };
            desc.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
            desc.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
            desc.DepthStencilState = noDepth;
            desc.SampleMask = UINT_MAX;
            desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = ColorFormat;
            desc.SampleDesc.Count = 1;
            desc.DSVFormat = DXGI_FORMAT_UNKNOWN;

            ThrowIfFailed(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(mTAAPSO.GetAddressOf())));
            mTAAPSO->SetName(L"TAA Resolve PSO");
        }

        {
            auto vs = d3dUtil::CompileShader(L"Shaders\\PostProcess.hlsl", nullptr, "VS", "vs_5_0");
            auto ps = d3dUtil::CompileShader(L"Shaders\\PostProcess.hlsl", nullptr, "PS", "ps_5_0");

            D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
            desc.pRootSignature = mPostProcessRootSig.Get();
            desc.VS = { reinterpret_cast<BYTE*>(vs->GetBufferPointer()), vs->GetBufferSize() };
            desc.PS = { reinterpret_cast<BYTE*>(ps->GetBufferPointer()), ps->GetBufferSize() };
            desc.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
            desc.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
            desc.DepthStencilState = noDepth;
            desc.SampleMask = UINT_MAX;
            desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = backBufferFormat;
            desc.SampleDesc.Count = 1;
            desc.DSVFormat = DXGI_FORMAT_UNKNOWN;

            ThrowIfFailed(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(mPostProcessPSO.GetAddressOf())));
            mPostProcessPSO->SetName(L"PostProcess PSO");
        }
    }

    DXGI_FORMAT mBackBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    UINT mRtvDescSize = 0;
    UINT mSrvDescSize = 0;

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> mRtvHeap;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> mTAARootSig;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> mPostProcessRootSig;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> mTAAPSO;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> mPostProcessPSO;

    Microsoft::WRL::ComPtr<ID3D12Resource> mSceneColorTex;
    Microsoft::WRL::ComPtr<ID3D12Resource> mHistoryTex[2];

    CD3DX12_CPU_DESCRIPTOR_HANDLE mSceneColorRTV = {};
    CD3DX12_CPU_DESCRIPTOR_HANDLE mHistoryRTV[2] = {};
    CD3DX12_GPU_DESCRIPTOR_HANDLE mSceneColorSRV = {};
    CD3DX12_GPU_DESCRIPTOR_HANDLE mHistorySRV[2] = {};

    int mHistoryIndex = 0;
};