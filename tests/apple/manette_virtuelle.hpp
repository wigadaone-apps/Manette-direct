// SPDX-License-Identifier: GPL-3.0-only
// A controller that exists only for the tests: macOS sees it arrive, reads its
// reports and gives it to apps like a real one over Bluetooth. Needs the
// com.apple.developer.hid.virtual.device right (manette_virtuelle.plist).
#pragma once

#import <Foundation/Foundation.h>
#import <IOKit/hid/IOHIDKeys.h>
#import <IOKit/hidsystem/IOHIDUserDevice.h>
#include <mach/mach_time.h>

#include <cstdint>

namespace essai
{
// The order of the 8BitDo controllers over Bluetooth, which is Android's:
// buttons 1 to 15 are A, B, C, X, Y, Z, LB, RB, LT, RT, View, Menu, Guide, L3, R3.
enum VirtualButton : std::uint16_t
{
    kA = 1 << 0, kB = 1 << 1, kX = 1 << 3, kY = 1 << 4, kLB = 1 << 6, kRB = 1 << 7, kLT = 1 << 8, kRT = 1 << 9,
    kView = 1 << 10, kMenu = 1 << 11, kGuide = 1 << 12, kL3 = 1 << 13, kR3 = 1 << 14
};

class VirtualPad
{
  public:
    struct Report
    {
        std::uint16_t buttons = 0;
        // Clockwise from up, 8 at rest.
        std::uint8_t hat = 8;
        std::uint8_t x = 128, y = 128, z = 128, rz = 128, right_trigger = 0, left_trigger = 0;
    };

    VirtualPad(NSString* name, int vendor, int product)
    {
        static const std::uint8_t descriptor[] = {
            0x05, 0x01, 0x09, 0x05, 0xa1, 0x01, 0x85, 0x01, 0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00,
            0x46, 0x3b, 0x01, 0x65, 0x14, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x45, 0x00, 0x65, 0x00, 0x75, 0x04, 0x95,
            0x01, 0x81, 0x03, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x15, 0x00, 0x26, 0xff, 0x00,
            0x75, 0x08, 0x95, 0x04, 0x81, 0x02, 0x05, 0x02, 0x09, 0xc4, 0x09, 0xc5, 0x95, 0x02, 0x81, 0x02, 0x05, 0x09,
            0x19, 0x01, 0x29, 0x0f, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0f, 0x81, 0x02, 0x95, 0x01, 0x81, 0x03, 0xc0};
        NSDictionary* properties = @{
            @kIOHIDReportDescriptorKey : [NSData dataWithBytes:descriptor length:sizeof descriptor],
            @kIOHIDVendorIDKey : @(vendor), @kIOHIDProductIDKey : @(product), @kIOHIDProductKey : name,
            @kIOHIDTransportKey : @"Bluetooth", @kIOHIDVersionNumberKey : @0x0100,
            @kIOHIDSerialNumberKey : @"E4-17-D8-00-00-01", @kIOHIDPrimaryUsagePageKey : @1, @kIOHIDPrimaryUsageKey : @5};
        device_ = IOHIDUserDeviceCreateWithProperties(kCFAllocatorDefault, (__bridge CFDictionaryRef)properties, 0);
        if (!device_) return;
        IOHIDUserDeviceSetDispatchQueue(device_, dispatch_queue_create("essai.manette", DISPATCH_QUEUE_SERIAL));
        const auto device = device_;
        IOHIDUserDeviceSetCancelHandler(device_, ^{ CFRelease(device); });
        IOHIDUserDeviceActivate(device_);
        Send({});
    }
    ~VirtualPad() { if (device_) IOHIDUserDeviceCancel(device_); }
    VirtualPad(const VirtualPad&) = delete;
    VirtualPad& operator=(const VirtualPad&) = delete;

    explicit operator bool() const { return device_ != nullptr; }

    bool Send(const Report& report)
    {
        const std::uint8_t bytes[] = {1, report.hat, report.x, report.y, report.z, report.rz, report.right_trigger,
                                      report.left_trigger, static_cast<std::uint8_t>(report.buttons),
                                      static_cast<std::uint8_t>(report.buttons >> 8)};
        return device_ && IOHIDUserDeviceHandleReportWithTimeStamp(device_, mach_absolute_time(), bytes, sizeof bytes) ==
                              kIOReturnSuccess;
    }
    bool Press(std::uint16_t buttons)
    {
        Report report;
        report.buttons = buttons;
        return Send(report);
    }

  private:
    IOHIDUserDeviceRef device_ = nullptr;
};
} // namespace essai
