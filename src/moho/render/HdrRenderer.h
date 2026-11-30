#pragma once

#include <memory>

namespace gpg::gal
{
  class Device;
  class GpuProgram;
} // namespace gpg::gal

namespace moho
{
  class CD3DRenderTarget;
  class ID3DRenderTarget;

  extern int ren_Hdr;
  extern int ren_HdrCurve;
  extern float ren_HdrExposure;
  extern float ren_HdrKnee;
  extern int ren_HdrDebug;

  /**
   * Engine addition (`ren_Hdr`, issue #511): the first world view draws into a floating-point frame
   * (R16G16B16A16_FLOAT) instead of the 8-bit head, so light above white survives until one tone-map pass
   * writes the head. Direct3D 12 and Vulkan; off by default.
   *
   * Every world pass binds the head through the device's writer lock (`CD3DDevice::SetRenderTarget2`,
   * `GetWriterLock1`) and the water and effects read the view's frame copy (`WRenViewport::mPrimaryTargetLocks`).
   * `BeginView` swaps both for float targets of the head's size, so those passes draw unchanged; `EndView` maps
   * the float frame into the head over the current viewport and puts both back. The post passes (TAA, FXAA,
   * sharpening, grading), the view's overlay, the bloom and the interface then run on the 8-bit head as before.
   */
  class HdrRenderer
  {
  public:
    [[nodiscard]] static HdrRenderer& Get();

    /**
     * Starts the float frame for one world view on `head`, whose frame copy is `frameCopy`: the float frame
     * starts as a copy of what the head holds, and is bound with the head's depth. Returns whether it started;
     * when it doesn't, nothing was changed.
     */
    bool BeginView(int head, std::shared_ptr<CD3DRenderTarget>& frameCopy);

    /** Maps the float frame into the head and restores the head and the frame copy. Does nothing if not begun. */
    void EndView();

    /** Whether the float frame is bound now (between `BeginView` and `EndView`): light above white is kept. */
    [[nodiscard]] bool InView() const noexcept
    {
      return mInView;
    }

    /** Ends a view that `BeginView` started when the scope is left by any path (`EndView` is idempotent). */
    struct ViewScope
    {
      ~ViewScope()
      {
        HdrRenderer::Get().EndView();
      }
    };

  private:
    [[nodiscard]] bool IsSupported();
    [[nodiscard]] bool EnsureTargets(int width, int height);

    gpg::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<gpg::gal::GpuProgram> mProgram;
    int mWidth = 0;
    int mHeight = 0;
    // Outside a view: the float frame and the float frame copy. Inside one: the head's own lock and the view's
    // own frame copy, which `EndView` swaps back.
    std::shared_ptr<ID3DRenderTarget> mScene;
    std::shared_ptr<CD3DRenderTarget> mCopy;
    std::shared_ptr<CD3DRenderTarget>* mCopySlot = nullptr;
    int mHead = -1;
    bool mInView = false;
  };
} // namespace moho
