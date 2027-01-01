// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01: ui/night_backdrop.hpp as a picture for AppKit.
#pragma once

#include "ui/night_backdrop.hpp"

#import <AppKit/AppKit.h>

#include <algorithm>

namespace lunaone::apple
{
// The caller releases it.
inline CGImageRef CreateNightImage(NSSize size, CGFloat pixel)
{
    const int width = std::max(1, static_cast<int>(size.width * pixel)), height = std::max(1, static_cast<int>(size.height * pixel));
    const auto pixels = lunanx::ui::NightBackdrop(width, height);
    NSData* data = [NSData dataWithBytes:pixels.data() length:pixels.size()];
    CGDataProviderRef provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGImageRef image = CGImageCreate(width, height, 8, 32, static_cast<size_t>(width) * 4, space,
                                     static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst) | kCGBitmapByteOrder32Little,
                                     provider, nullptr, false, kCGRenderingIntentDefault);
    CGColorSpaceRelease(space);
    CGDataProviderRelease(provider);
    return image;
}
} // namespace lunaone::apple
