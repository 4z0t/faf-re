#include "moho/render/HdrRenderer.h"

#include <algorithm>
#include <utility>

#include "gpg/core/utils/Logging.h"
#include "gpg/gal/Device.hpp"
#include "gpg/gal/DeviceContext.hpp"
#include "gpg/gal/GpuDriven.h"
#include "gpg/gal/RenderProfiler.h"
#include "moho/console/CConCommand.h"
#include "moho/render/HdrShader.h"
#include "moho/render/ID3DRenderTarget.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "Wm3IVector2.h"

namespace moho
{
  int ren_Hdr = 0;

  TConVar<int> gTConVar_ren_Hdr(
    "ren_Hdr",
    "Draw the main world view into a floating-point frame and map it to the screen with ren_HdrCurve, on Direct3D 12 "
    "and Vulkan: 1 on, 0 (the default) off.",
    &ren_Hdr
  );

  int ren_HdrCurve = 2;

  TConVar<int> gTConVar_ren_HdrCurve(
    "ren_HdrCurve",
    "Tone curve of ren_Hdr: 0 clamp (the 8-bit picture), 1 the ACES filmic fit, 2 (the default) roll-off (linear "
    "light below ren_HdrKnee unchanged, highlights compressed above it, so the interface drawn in the world keeps its "
    "colours).",
    &ren_HdrCurve
  );

  float ren_HdrExposure = 1.0f;

  TConVar<float> gTConVar_ren_HdrExposure(
    "ren_HdrExposure",
    "Multiplier on linear light before ren_HdrCurve, 0.05 to 8 (1 the default; the ACES fit adds its own 1.1, which "
    "keeps the mean brightness of land views about where the 8-bit picture has it).",
    &ren_HdrExposure
  );

  float ren_HdrKnee = 0.6f;

  TConVar<float> gTConVar_ren_HdrKnee(
    "ren_HdrKnee",
    "Linear light below which ren_HdrCurve 2 changes nothing (0.6 by default), 0.1 to 0.95.",
    &ren_HdrKnee
  );

  int ren_HdrDebug = 0;

  TConVar<int> gTConVar_ren_HdrDebug(
    "ren_HdrDebug",
    "Measuring view of ren_Hdr: 1 shows white where any channel of the frame is above 1 and black elsewhere; 0 (the "
    "default) off.",
    &ren_HdrDebug
  );

  namespace
  {
    // Render-target format token for R16G16B16A16_FLOAT (gpg/gal/backends/dxgi/DxgiFormats.cpp).
    constexpr int kFloatFrameFormat = 9;
  } // namespace

  HdrRenderer& HdrRenderer::Get()
  {
    static HdrRenderer sRenderer;
    return sRenderer;
  }

  bool HdrRenderer::IsSupported()
  {
    gpg::gal::Device* const device = gpg::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = HdrRenderer();
      mDevice = device;
      gpg::gal::DeviceContext* const context = device->GetDeviceContext();
      const bool modern = context != nullptr &&
        (context->mDeviceType == gpg::gal::DeviceApi::Direct3D12 ||
         context->mDeviceType == gpg::gal::DeviceApi::Vulkan);
      if (modern && (device->GetGpuDrivenFeatures() & gpg::gal::kGpuFeatureVertexPulling) != 0U) {
        gpg::gal::GpuProgramDesc desc{};
        desc.name = "Hdr";
        desc.source = kHdrShaderSource;
        desc.sourceBytes = sizeof(kHdrShaderSource) - 1U;
        desc.vertexEntry = "HdrVS";
        desc.pixelEntry = "HdrPS";
        desc.blend = gpg::gal::GpuBlend::Opaque;
        desc.colorWriteMask = 0x0FU; // alpha too: the glow amount and the water mask the later passes read
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullBackFaces = false;
        desc.sampler = gpg::gal::GpuSampler::LinearClamp;
        mProgram = device->CreateGpuProgram(desc);
      }
      mSupported = mProgram != nullptr;
      if (mSupported) {
        gpg::Logf("Hdr: floating-point world frame available on this renderer (ren_Hdr %d)", ren_Hdr);
      }
    }
    return mSupported;
  }

  bool HdrRenderer::EnsureTargets(
    const int width,
    const int height
  )
  {
    if (width == mWidth && height == mHeight && mScene && mCopy) {
      return true;
    }
    mWidth = width;
    mHeight = height;
    mScene.reset();
    mCopy.reset();
    ID3DDeviceResources* const resources = D3D_GetDevice()->GetResources();
    ID3DDeviceResources::RenderTargetHandle scene{};
    resources->CreateRenderTarget(scene, width, height, kFloatFrameFormat);
    ID3DDeviceResources::RenderTargetHandle copy{};
    resources->CreateRenderTarget(copy, width, height, kFloatFrameFormat);
    mScene = scene;
    mCopy = copy;
    if (!mScene || !mCopy) {
      gpg::Logf("Hdr: float frame %dx%d could not be created; ren_Hdr off for this device", width, height);
      mScene.reset();
      mCopy.reset();
      mSupported = false;
      return false;
    }
    return true;
  }

  bool HdrRenderer::BeginView(
    const int head,
    std::shared_ptr<CD3DRenderTarget>& frameCopy
  )
  {
    if (mInView || ren_Hdr == 0 || head < 0 || head > 1 || !frameCopy || !IsSupported()) {
      return false;
    }
    CD3DDevice* const device = D3D_GetDevice();
    std::shared_ptr<ID3DRenderTarget>& headLock = device->mRenderTargetLocks[head];
    const int width = device->GetHeadWidth(static_cast<unsigned int>(head));
    const int height = device->GetHeadHeight(static_cast<unsigned int>(head));
    if (!headLock || width <= 0 || height <= 0 || !EnsureTargets(width, height)) {
      return false;
    }

    Wm3::Vector2i viewPos{};
    Wm3::Vector2i viewSize{};
    float viewMinZ = 0.0f;
    float viewMaxZ = 1.0f;
    device->GetView(&viewPos, &viewSize, &viewMinZ, &viewMaxZ);

    const gpg::gal::RenderProfileScope profile("HdrBegin"); // FAF instrumentation (gpg/gal/RenderProfiler.h)
    // The float frame starts as what the head holds (its clear, the interface frames under the view), converted
    // by the backend's blit, so a pass that leaves pixels untouched shows what it would have shown.
    device->SetViewRect(headLock.get(), mScene.get(), nullptr, nullptr);
    std::swap(headLock, mScene);
    std::swap(frameCopy, mCopy);
    mCopySlot = &frameCopy;
    mHead = head;
    mInView = true;

    device->SetRenderTarget2(head, false, 0, 1.0f, 0);
    device->SetViewport(&viewPos, &viewSize, viewMinZ, viewMaxZ);
    return true;
  }

  void HdrRenderer::EndView()
  {
    if (!mInView) {
      return;
    }
    mInView = false;
    const gpg::gal::RenderProfileScope profile("HdrToneMap"); // FAF instrumentation (gpg/gal/RenderProfiler.h)
    CD3DDevice* const device = D3D_GetDevice();
    std::swap(device->mRenderTargetLocks[mHead], mScene);
    std::swap(*mCopySlot, mCopy);
    mCopySlot = nullptr;

    Wm3::Vector2i viewPos{};
    Wm3::Vector2i viewSize{};
    float viewMinZ = 0.0f;
    float viewMaxZ = 1.0f;
    device->GetView(&viewPos, &viewSize, &viewMinZ, &viewMaxZ);
    device->SetRenderTarget2(mHead, false, 0, 1.0f, 0);
    device->SetViewport(&viewPos, &viewSize, viewMinZ, viewMaxZ);

    ID3DRenderTarget::SurfaceHandle scene{};
    (void)mScene->GetSurface(scene);
    if (!scene) {
      return;
    }
    const float constants[4] = {
      std::clamp(ren_HdrExposure, 0.05f, 8.0f),
      static_cast<float>(std::clamp(ren_HdrCurve, 0, 2)),
      ren_HdrDebug != 0 ? 1.0f : 0.0f,
      std::clamp(ren_HdrKnee, 0.1f, 0.95f),
    };
    gpg::gal::GpuDrawCall draw{};
    draw.program = mProgram.get();
    draw.bindings.constants = constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.targets[0] = scene.get();
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho
