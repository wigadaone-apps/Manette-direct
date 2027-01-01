// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#import <QuartzCore/QuartzCore.h>
#include <CoreVideo/CoreVideo.h>

#include <functional>
#include <memory>

namespace lunaone::apple
{

// The picture path of LunaNX and NxNow on Metal. The decoder's 4:2:0 planes
// reach the GPU without a copy and are converted with the BT.601, BT.709 or
// BT.2020 matrix read as limited range (Luna can flag full range for limited
// samples). A spatial pass then smooths low-contrast compression blocks and
// restores bounded edge detail, after the deblocking pass when it is on.
// Neither adds a buffered frame.
class MetalVideoRenderer
{
  public:
    struct Filter
    {
        float denoise;
        float sharpen;
        // Settings › Advanced settings › Deblocking filter: a pass that smooths
        // the blocks compression leaves on the luma plane, on the GPU.
        bool deblock = false;
    };

    // Returns null when Metal or the shader is unavailable. `immediate`: pictures
    // reach the screen without waiting for its refresh.
    static std::unique_ptr<MetalVideoRenderer> Create(Filter filter, bool immediate);
    ~MetalVideoRenderer();
    MetalVideoRenderer(const MetalVideoRenderer&) = delete;
    MetalVideoRenderer& operator=(const MetalVideoRenderer&) = delete;

    CALayer* Layer() const;

    // All below on one thread, which need not be the interface's.
    // The size to draw at, in the screen's own pixels.
    void SetSize(CGSize pixels);
    // Two at first: what waits for the screen is one picture at most. Three when
    // the caller sees to that itself.
    void SetSurfaces(int count);
    // Draws a picture aspect-fit and hands it to the screen for its next
    // refresh. Waits for a surface to draw on first, and only then asks `take`
    // for the picture (retained, or none): the newest one, not the one there
    // was before the wait. `shown` is called from another thread once the
    // screen shows it, with the time it did (CACurrentMediaTime), 0 when it
    // never will. False when nothing was drawn.
    bool Render(const std::function<CVPixelBufferRef()>& take, std::function<void(CFTimeInterval at)> shown);

  private:
    struct State;
    explicit MetalVideoRenderer(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

} // namespace lunaone::apple
