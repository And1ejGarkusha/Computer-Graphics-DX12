#pragma once

#include "d3dUtil.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>

#pragma warning(push)
#pragma warning(disable : 4061 4062)
#include "ffx_api/ffx_api.h"
#include "ffx_api/ffx_api_types.h"
#include "ffx_api/ffx_upscale.h"
#include "ffx_api/dx12/ffx_api_dx12.h"
#pragma warning(pop)

enum class FsrQualityMode : int
{
    NativeAA = 0,
    Quality = 1,
    Balanced = 2,
    Performance = 3,
    UltraPerformance = 4
};

class FSR3Pass
{
public:
    FSR3Pass() = default;
    ~FSR3Pass() { Shutdown(); }

    FSR3Pass(const FSR3Pass&) = delete;
    FSR3Pass& operator=(const FSR3Pass&) = delete;

    bool Initialize(ID3D12Device* device, UINT displayWidth, UINT displayHeight)
    {
        mDevice = device;

        if (!LoadDll())
            return false;

        return CreateOrResizeContext(displayWidth, displayHeight);
    }

    bool OnResize(UINT displayWidth, UINT displayHeight)
    {
        if (!mDllLoaded || !mDevice)
            return false;

        return CreateOrResizeContext(displayWidth, displayHeight);
    }

    void Shutdown()
    {
        DestroyContext();
        if (mDllModule)
        {
            FreeLibrary(mDllModule);
            mDllModule = nullptr;
        }
        mDllLoaded = false;
        mCreateContext = nullptr;
        mDestroyContext = nullptr;
        mDispatch = nullptr;
        mQuery = nullptr;
        mConfigure = nullptr;
    }

    bool IsAvailable() const { return mDllLoaded && mContext != nullptr; }

    void QueryRenderResolution(
        UINT displayWidth,
        UINT displayHeight,
        FsrQualityMode mode,
        UINT& outRenderWidth,
        UINT& outRenderHeight) const
    {
        const UINT safeW = (std::max)(1u, displayWidth);
        const UINT safeH = (std::max)(1u, displayHeight);

        if (mDllLoaded && mQuery && mDevice)
        {
            ffxCreateBackendDX12Desc backendDesc = {};
            backendDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
            backendDesc.device = mDevice;

            uint32_t rw = safeW;
            uint32_t rh = safeH;

            ffxQueryDescUpscaleGetRenderResolutionFromQualityMode q = {};
            q.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETRENDERRESOLUTIONFROMQUALITYMODE;
            q.header.pNext = &backendDesc.header;
            q.displayWidth = safeW;
            q.displayHeight = safeH;
            q.qualityMode = ToFfxQualityMode(mode);
            q.pOutRenderWidth = &rw;
            q.pOutRenderHeight = &rh;

            if (mQuery(mContext ? &mContext : nullptr, &q.header) == FFX_API_RETURN_OK && rw > 0 && rh > 0)
            {
                outRenderWidth = rw;
                outRenderHeight = rh;
                return;
            }
        }

        float ratio = 1.0f;
        switch (mode)
        {
        case FsrQualityMode::NativeAA:         ratio = 1.0f; break;
        case FsrQualityMode::Quality:          ratio = 1.5f; break;
        case FsrQualityMode::Balanced:         ratio = 1.7f; break;
        case FsrQualityMode::Performance:      ratio = 2.0f; break;
        case FsrQualityMode::UltraPerformance: ratio = 3.0f; break;
        }
        outRenderWidth = (std::max)(1u, static_cast<UINT>(safeW / ratio));
        outRenderHeight = (std::max)(1u, static_cast<UINT>(safeH / ratio));
    }

    void GetJitterOffset(
        uint32_t frameIndex,
        UINT renderWidth,
        UINT displayWidth,
        float& outJitterX,
        float& outJitterY) const
    {
        if (mContext && mQuery)
        {
            int32_t phaseCount = 0;
            ffxQueryDescUpscaleGetJitterPhaseCount phaseQuery = {};
            phaseQuery.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTERPHASECOUNT;
            phaseQuery.renderWidth = renderWidth;
            phaseQuery.displayWidth = displayWidth;
            phaseQuery.pOutPhaseCount = &phaseCount;

            if (mQuery(&mContext, &phaseQuery.header) == FFX_API_RETURN_OK && phaseCount > 0)
            {
                ffxQueryDescUpscaleGetJitterOffset offsetQuery = {};
                offsetQuery.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTEROFFSET;
                offsetQuery.index = static_cast<int32_t>(frameIndex % static_cast<uint32_t>(phaseCount));
                offsetQuery.phaseCount = phaseCount;
                offsetQuery.pOutX = &outJitterX;
                offsetQuery.pOutY = &outJitterY;

                if (mQuery(&mContext, &offsetQuery.header) == FFX_API_RETURN_OK)
                    return;
            }
        }

        const uint32_t idx = (frameIndex % 16u) + 1u;
        outJitterX = Halton(idx, 2u) - 0.5f;
        outJitterY = Halton(idx, 3u) - 0.5f;
    }

    bool Dispatch(
        ID3D12GraphicsCommandList* cmdList,
        ID3D12Resource* colorInput,
        ID3D12Resource* depthInput,
        ID3D12Resource* motionVectorsInput,
        ID3D12Resource* outputTex,
        UINT renderWidth,
        UINT renderHeight,
        UINT displayWidth,
        UINT displayHeight,
        float jitterX,
        float jitterY,
        float deltaTimeMs,
        bool resetHistory,
        float cameraNearZ,
        float cameraFarZ,
        float cameraFovYRadians,
        bool enableSharpening,
        float sharpness,
        bool drawDebugView)
    {
        if (!IsAvailable() || !mDispatch || !cmdList)
            return false;

        ffxDispatchDescUpscale d = {};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        d.commandList = cmdList;

        d.color = ffxApiGetResourceDX12(colorInput, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ, 0);
        d.depth = ffxApiGetResourceDX12(depthInput, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ, 0);
        d.motionVectors = ffxApiGetResourceDX12(motionVectorsInput, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ, 0);
        d.exposure = FfxApiResource{};
        d.reactive = FfxApiResource{};
        d.transparencyAndComposition = FfxApiResource{};
        d.output = ffxApiGetResourceDX12(outputTex, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS, 0);

        d.jitterOffset.x = jitterX;
        d.jitterOffset.y = jitterY;

        d.motionVectorScale.x = -static_cast<float>(renderWidth);
        d.motionVectorScale.y = -static_cast<float>(renderHeight);

        d.renderSize = { renderWidth, renderHeight };
        d.upscaleSize = { displayWidth, displayHeight };

        d.enableSharpening = enableSharpening;
        d.sharpness = sharpness;
        d.frameTimeDelta = (std::max)(deltaTimeMs, 0.01f);
        d.preExposure = 1.0f;
        d.reset = resetHistory;

        d.cameraNear = cameraNearZ;
        d.cameraFar = cameraFarZ;
        d.cameraFovAngleVertical = cameraFovYRadians;
        d.viewSpaceToMetersFactor = 1.0f;
        d.flags = drawDebugView ? FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW : 0u;

        ffxReturnCode_t rc = mDispatch(&mContext, &d.header);
        if (rc != FFX_API_RETURN_OK)
        {
            char msg[128];
            sprintf_s(msg, "[FSR3] ffxDispatch failed with code %u\n", rc);
            OutputDebugStringA(msg);
            return false;
        }
        return true;
    }

private:
    bool LoadDll()
    {
        if (mDllLoaded)
            return true;

        mDllModule = LoadLibraryW(L"amd_fidelityfx_dx12.dll");
        if (!mDllModule)
            mDllModule = LoadLibraryW(L"Deps\\ffx_api\\amd_fidelityfx_dx12.dll");

        if (!mDllModule)
        {
            OutputDebugStringA("[FSR3] amd_fidelityfx_dx12.dll not found. Put it in project root or next to exe.\n");
            return false;
        }

        mCreateContext = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(mDllModule, "ffxCreateContext"));
        mDestroyContext = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(mDllModule, "ffxDestroyContext"));
        mDispatch = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(mDllModule, "ffxDispatch"));
        mQuery = reinterpret_cast<PfnFfxQuery>(GetProcAddress(mDllModule, "ffxQuery"));
        mConfigure = reinterpret_cast<PfnFfxConfigure>(GetProcAddress(mDllModule, "ffxConfigure"));

        if (!mCreateContext || !mDestroyContext || !mDispatch || !mQuery)
        {
            OutputDebugStringA("[FSR3] Failed to resolve ffx_* exports from amd_fidelityfx_dx12.dll.\n");
            FreeLibrary(mDllModule);
            mDllModule = nullptr;
            return false;
        }

        mDllLoaded = true;
        return true;
    }

    bool CreateOrResizeContext(UINT displayWidth, UINT displayHeight)
    {
        DestroyContext();

        const UINT safeW = (std::max)(1u, displayWidth);
        const UINT safeH = (std::max)(1u, displayHeight);

        ffxCreateBackendDX12Desc backendDesc = {};
        backendDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
        backendDesc.device = mDevice;

        ffxCreateContextDescUpscale createDesc = {};
        createDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        createDesc.header.pNext = &backendDesc.header;
        createDesc.maxRenderSize = { safeW, safeH };
        createDesc.maxUpscaleSize = { safeW, safeH };
        createDesc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;

#if defined(_DEBUG)
        createDesc.flags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING;
        createDesc.fpMessage = &FSR3Pass::FfxMessageCallback;
#endif

        ffxReturnCode_t rc = mCreateContext(&mContext, &createDesc.header, nullptr);
        if (rc != FFX_API_RETURN_OK)
        {
            char msg[128];
            sprintf_s(msg, "[FSR3] ffxCreateContext failed with code %u\n", rc);
            OutputDebugStringA(msg);
            mContext = nullptr;
            return false;
        }
        return true;
    }

    void DestroyContext()
    {
        if (mContext && mDestroyContext)
        {
            mDestroyContext(&mContext, nullptr);
            mContext = nullptr;
        }
    }

    static uint32_t ToFfxQualityMode(FsrQualityMode mode)
    {
        switch (mode)
        {
        case FsrQualityMode::NativeAA:         return FFX_UPSCALE_QUALITY_MODE_NATIVEAA;
        case FsrQualityMode::Quality:          return FFX_UPSCALE_QUALITY_MODE_QUALITY;
        case FsrQualityMode::Balanced:         return FFX_UPSCALE_QUALITY_MODE_BALANCED;
        case FsrQualityMode::Performance:      return FFX_UPSCALE_QUALITY_MODE_PERFORMANCE;
        case FsrQualityMode::UltraPerformance: return FFX_UPSCALE_QUALITY_MODE_ULTRA_PERFORMANCE;
        default:                               return FFX_UPSCALE_QUALITY_MODE_QUALITY;
        }
    }

    static void FfxMessageCallback(uint32_t type, const wchar_t* message)
    {
        if (!message) return;
        OutputDebugStringW(type == FFX_API_MESSAGE_TYPE_ERROR ? L"[FSR3 ERROR] " : L"[FSR3 WARN] ");
        OutputDebugStringW(message);
        OutputDebugStringW(L"\n");
    }

    static float Halton(uint32_t index, uint32_t base)
    {
        float f = 1.0f;
        float r = 0.0f;
        uint32_t i = index;
        while (i > 0)
        {
            f /= static_cast<float>(base);
            r += f * static_cast<float>(i % base);
            i /= base;
        }
        return r;
    }

    ID3D12Device* mDevice = nullptr;
    HMODULE mDllModule = nullptr;
    bool mDllLoaded = false;

    PfnFfxCreateContext  mCreateContext = nullptr;
    PfnFfxDestroyContext mDestroyContext = nullptr;
    PfnFfxDispatch       mDispatch = nullptr;
    PfnFfxQuery          mQuery = nullptr;
    PfnFfxConfigure      mConfigure = nullptr;

    mutable ffxContext mContext = nullptr;
};