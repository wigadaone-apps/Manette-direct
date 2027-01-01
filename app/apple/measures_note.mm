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
// The lines, on `rows` rows: the last ones each on its own, the first ones
// together.
NSAttributedString* Written(const std::vector<std::string>& lines, std::size_t rows, double size, double light)
{
    auto text = [NSMutableString string];
    for (std::size_t i = 0; i < lines.size(); ++i)
    {
        if (i) [text appendString:i + rows > lines.size() ? @"\n" : @"     "];
        [text appendString:[NSString stringWithUTF8String:lines[i].c_str()] ?: @""];
    }
    auto paragraph = [NSMutableParagraphStyle new];
    paragraph.alignment = NSTextAlignmentRight;
    paragraph.minimumLineHeight = paragraph.maximumLineHeight = std::ceil(size * 1.4);
    return [[NSAttributedString alloc] initWithString:text
        attributes:@{NSFontAttributeName : [NSFont monospacedDigitSystemFontOfSize:size weight:NSFontWeightMedium],
                     NSForegroundColorAttributeName : [NSColor colorWithSRGBRed:.93 green:.95 blue:1 alpha:light],
                     NSParagraphStyleAttributeName : paragraph}];
}

// On a canvas of its own. Over the picture, on a dark card with that much room
// around; in a bar, none.
MetalVideoRenderer::Note Painted(NSAttributedString* text, NSSize needed, double edge, double scale)
{
    MetalVideoRenderer::Note note;
    note.width = static_cast<int>(std::ceil(needed.width + 2 * edge));
    note.height = static_cast<int>(std::ceil(needed.height + 1.5 * edge));
    note.pixels.assign(static_cast<std::size_t>(note.width) * static_cast<std::size_t>(note.height) * 4, 0);
    const auto colours = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    const auto canvas = CGBitmapContextCreate(note.pixels.data(), static_cast<std::size_t>(note.width),
        static_cast<std::size_t>(note.height), 8, static_cast<std::size_t>(note.width) * 4, colours,
        static_cast<std::uint32_t>(kCGImageAlphaPremultipliedFirst) | static_cast<std::uint32_t>(kCGBitmapByteOrder32Little));
    CGColorSpaceRelease(colours);
    if (!canvas) return {};
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:canvas flipped:NO];
    const NSRect all = NSMakeRect(0, 0, note.width, note.height);
    if (edge > 0)
    {
        [[NSColor colorWithSRGBRed:.03 green:.05 blue:.09 alpha:.72] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:all xRadius:10 * scale yRadius:10 * scale] fill];
    }
    [text drawInRect:NSInsetRect(all, edge, edge * .75)];
    [NSGraphicsContext restoreGraphicsState];
    CGContextRelease(canvas);
    return note;
}

// In a bar of that height, on as few rows as stay easy to read; nothing when it
// does not hold them.
NSAttributedString* Fitted(const std::vector<std::string>& lines, double bar, double room, double scale, double light)
{
    for (std::size_t rows = 1; rows <= lines.size(); ++rows)
    {
        double size = std::min(14 * scale, bar * .92 / (1.4 * static_cast<double>(rows)));
        if (size < 10 * scale) break;
        auto text = Written(lines, rows, size, light);
        if (const double width = text.size.width; width > room)
        {
            size = std::floor(size * room / width * 2) / 2;
            text = Written(lines, rows, size, light);
        }
        if (size >= 10 * scale && text.size.width <= room && text.size.height <= bar) return text;
    }
    return nil;
}
} // namespace

std::vector<MetalVideoRenderer::Note> MeasuresNotes(const std::vector<std::string>& lines, const std::vector<std::string>& details,
                                                    CGSize view, double scale, int width, int height)
{
    @autoreleasepool
    {
        std::vector<MetalVideoRenderer::Note> notes;
        if (lines.empty() || view.width < 1 || view.height < 1 || scale <= 0) return notes;
        const double fit = width > 0 && height > 0 ? std::min(view.width / width, view.height / height) : 0;
        const double bar = fit > 0 ? std::floor((view.height - std::round(height * fit)) / 2) : 0;
        const double margin = 16 * scale, room = view.width - 2 * margin;
        // At the right of the picture, its middle at that height.
        const auto add = [&](NSAttributedString* text, double edge, double middle) {
            auto note = Painted(text, text.size, edge, scale);
            if (note.width > view.width || note.height > view.height) return;
            note.x = static_cast<int>(view.width - margin) - note.width;
            note.y = static_cast<int>(std::floor(middle - note.height / 2.0));
            notes.push_back(std::move(note));
        };
        if (NSAttributedString* const text = Fitted(lines, bar, room, scale, 1))
        {
            add(text, 0, bar / 2);
            if (NSAttributedString* const more = Fitted(details, bar, room, scale, .6)) add(more, 0, view.height - bar / 2);
        }
        else
        {
            // Over the picture, a dark card keeps it readable.
            NSAttributedString* const card = Written(lines, lines.size(), 13 * scale, 1);
            const double edge = 11 * scale;
            add(card, edge, std::max(bar, margin) + (card.size.height + 1.5 * edge) / 2);
        }
        return notes;
    }
}
} // namespace lunaone::apple
