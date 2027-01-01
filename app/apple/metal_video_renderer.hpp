// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <CoreVideo/CoreVideo.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace lunaone::apple
{

// A picture drawn and not shown yet.
struct DrawnPicture
{
    id<CAMetalDrawable> drawable = nil;
    id<MTLCommandBuffer> commands = nil;
    // The GPU is done with it.
    bool Ready() const { return commands.status >= MTLCommandBufferStatusCompleted; }
};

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
    // Something to read over the picture, drawn in the picture itself: a view
    // above it would take away its direct way to the screen.
    struct Note
    {
        // B, G, R and premultiplied A, one of these pixels for one of the screen's.
        std::vector<std::uint8_t> pixels;
        int width = 0, height = 0;
        // Its top left corner.
        int x = 0, y = 0;
    };

    // Returns null when Metal or the shader is unavailable.
    static std::unique_ptr<MetalVideoRenderer> Create(Filter filter);
    ~MetalVideoRenderer();
    MetalVideoRenderer(const MetalVideoRenderer&) = delete;
    MetalVideoRenderer& operator=(const MetalVideoRenderer&) = delete;

    CALayer* Layer() const;
    // What the system says of the last pictures: 0 when they go straight to the
    // screen; nothing where it does not say. Main thread.
    std::optional<int> Composition() const;

    // All below on one thread, which need not be the interface's.
    // The size to draw at, in the screen's own pixels.
    void SetSize(CGSize pixels);
    // Two at first: what waits for the screen is one picture at most. Three when
    // the caller sees to that itself.
    void SetSurfaces(int count);
    // On at first: the system shows a picture at the start of a refresh. Off, as
    // soon as it is handed over, in the middle of one if need be.
    void SetDisplaySync(bool on);
    void SetNotes(const std::vector<Note>& notes);
    // When a picture was given to the GPU, and when the GPU began and ended it.
    struct Work
    {
        CFTimeInterval given, began, ended;
    };
    // What happens to a picture, told from other threads.
    struct Told
    {
        // The GPU is done with it.
        std::function<void(const Work& work)> drawn;
        // The screen shows it: the time it did, 0 when it never will.
        std::function<void(CFTimeInterval at)> shown;
    };
    // Draws a picture aspect-fit. Waits for a surface to draw on first, and only
    // then asks `take` for the picture (retained, or none): the newest one, not
    // the one there was before the wait. `present`: it goes to the screen as soon
    // as it is drawn; otherwise when the caller presents what this returns.
    // Times are CACurrentMediaTime's. Nothing when nothing was drawn.
    std::optional<DrawnPicture> Render(const std::function<CVPixelBufferRef()>& take, bool present, Told told);

  private:
    struct State;
    explicit MetalVideoRenderer(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

} // namespace lunaone::apple
