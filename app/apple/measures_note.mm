// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.

#include "measures_note.hpp"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <cmath>

namespace lunaone::apple
{
namespace
{
NSAttributedString* Written(const std::vector<std::string>& lines, NSString* between, double size)
{
    NSMutableArray<NSString*>* parts = [NSMutableArray array];
    for (const auto& line : lines)
        if (!line.empty()) [parts addObject:[NSString stringWithUTF8String:line.c_str()] ?: @""];
    auto paragraph = [NSMutableParagraphStyle new];
    paragraph.alignment = NSTextAlignmentRight;
    paragraph.minimumLineHeight = paragraph.maximumLineHeight = std::ceil(size * 1.4);
    return [[NSAttributedString alloc] initWithString:[parts componentsJoinedByString:between]
        attributes:@{NSFontAttributeName : [NSFont monospacedDigitSystemFontOfSize:size weight:NSFontWeightMedium],
                     NSForegroundColorAttributeName : [NSColor colorWithSRGBRed:.93 green:.95 blue:1 alpha:1],
                     NSParagraphStyleAttributeName : paragraph}];
}
} // namespace

MetalVideoRenderer::Note MeasuresNote(const std::vector<std::string>& lines, CGSize view, double scale, int width, int height)
{
    @autoreleasepool
    {
        MetalVideoRenderer::Note note;
        if (lines.empty() || view.width < 1 || view.height < 1 || scale <= 0) return note;
        const double fit = width > 0 && height > 0 ? std::min(view.width / width, view.height / height) : 0;
        const double bar = fit > 0 ? std::floor((view.height - std::round(height * fit)) / 2) : 0;
        const double margin = 16 * scale;

        // One line in the bar, as large as the bar and the screen allow.
        double size = std::clamp(bar * .42, 10 * scale, 14 * scale);
        const double room = view.width - 2 * margin;
        auto text = Written(lines, @"     ", size);
        NSSize needed = [text size];
        if (needed.width > room)
        {
            size = std::floor(size * room / needed.width * 2) / 2;
            text = Written(lines, @"     ", size);
            needed = [text size];
        }
        const bool one_line = size >= 9.5 * scale && needed.width <= room && needed.height <= bar;
        double edge = 0;
        if (!one_line)
        {
            text = Written(lines, @"\n", 13 * scale);
            needed = [text size];
            edge = 11 * scale;
        }
        note.width = static_cast<int>(std::ceil(needed.width + 2 * edge));
        note.height = static_cast<int>(std::ceil(needed.height + 1.5 * edge));
        if (note.width > view.width || note.height > view.height) return {};
        // Over the picture, a dark card keeps it readable.
        const bool over = note.height > bar;
        note.x = static_cast<int>(view.width - margin) - note.width;
        note.y = static_cast<int>(over ? std::max(bar, margin) : std::floor((bar - note.height) / 2));
        note.pixels.assign(static_cast<std::size_t>(note.width) * note.height * 4, 0);

        const auto colours = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        const auto canvas = CGBitmapContextCreate(note.pixels.data(), static_cast<std::size_t>(note.width),
            static_cast<std::size_t>(note.height), 8, static_cast<std::size_t>(note.width) * 4, colours,
            static_cast<std::uint32_t>(kCGImageAlphaPremultipliedFirst) | static_cast<std::uint32_t>(kCGBitmapByteOrder32Little));
        CGColorSpaceRelease(colours);
        if (!canvas) return {};
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:canvas flipped:NO];
        const NSRect all = NSMakeRect(0, 0, note.width, note.height);
        if (over)
        {
            [[NSColor colorWithSRGBRed:.03 green:.05 blue:.09 alpha:.72] setFill];
            [[NSBezierPath bezierPathWithRoundedRect:all xRadius:10 * scale yRadius:10 * scale] fill];
        }
        [text drawInRect:NSInsetRect(all, edge, edge * .75)];
        [NSGraphicsContext restoreGraphicsState];
        CGContextRelease(canvas);
        return note;
    }
}
} // namespace lunaone::apple
