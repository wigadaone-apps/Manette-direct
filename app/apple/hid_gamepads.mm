// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.

#include "hid_gamepads.hpp"
#include "core/runtime_journal.hpp"

#import <Foundation/Foundation.h>
#import <GameController/GameController.h>
#import <IOKit/hid/IOHIDLib.h>

#include <pthread.h>

#include <atomic>
#include <mutex>
#include <thread>

namespace lunaone::apple
{
using lunanx::input::GamepadState;
using lunanx::input::HidGamepad;

struct HidGamepads::Reader
{
    // A controller being read. Its memory stays put: IOKit keeps its address.
    struct Device
    {
        Reader* reader = nullptr;
        int id = 0;
        std::string name;
        IOHIDDeviceRef device = nullptr;
        IOHIDQueueRef queue = nullptr;
        // The state the reading thread works on; `published` is what others see.
        HidGamepad pad;
        GamepadState published;
    };

    mutable std::mutex mutex;
    std::vector<std::unique_ptr<Device>> devices;
    std::mutex listener_mutex;
    Listener listener;
    std::atomic<bool> every {false};
    int next_id = 1;
    IOHIDManagerRef manager = nullptr;
    CFRunLoopRef loop = nullptr;

    // What the pad logic reads, among all a device declares.
    static bool Useful(std::uint32_t page, std::uint32_t usage)
    {
        switch (page)
        {
        case HidGamepad::kButtons: return usage >= 1 && usage <= 32;
        case HidGamepad::kSimulation: return usage == HidGamepad::kAccelerator || usage == HidGamepad::kBrake;
        case HidGamepad::kConsumer: return usage == HidGamepad::kHome || usage == HidGamepad::kBack;
        case HidGamepad::kDesktop:
            return (usage >= HidGamepad::kX && usage <= HidGamepad::kRz) || usage == HidGamepad::kHat ||
                   usage == HidGamepad::kMainMenu;
        default: return false;
        }
    }

    static std::string Name(IOHIDDeviceRef device)
    {
        const auto value = IOHIDDeviceGetProperty(device, CFSTR(kIOHIDProductKey));
        if (!value || CFGetTypeID(value) != CFStringGetTypeID()) return "Manette";
        NSString* name = (__bridge NSString*)static_cast<CFStringRef>(value);
        return name.UTF8String ?: "Manette";
    }

    // What macOS reads well stays its own, unless asked otherwise.
    bool Left(IOHIDDeviceRef device) const { return !every.load() && [GCController supportsHIDDevice:device]; }

    void After(CFTimeInterval seconds, void (^work)(void))
    {
        CFRunLoopTimerRef timer = CFRunLoopTimerCreateWithHandler(kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + seconds,
                                                                  0, 0, 0, ^(CFRunLoopTimerRef) { work(); });
        CFRunLoopAddTimer(loop, timer, kCFRunLoopDefaultMode);
        CFRelease(timer);
    }

    // A controller arrives. macOS may need a moment to recognise it: one it
    // takes up must not play twice, read here and there.
    void Arrive(IOHIDDeviceRef device)
    {
        if (Left(device)) return;
        if (every.load()) { Attach(device); return; }
        const id kept = (__bridge id)device;
        After(0.15, ^{
            NSSet* connected = CFBridgingRelease(IOHIDManagerCopyDevices(manager));
            if ([connected containsObject:kept]) Attach((__bridge IOHIDDeviceRef)kept);
        });
        After(1, ^{ Review(); });
        After(4, ^{ Review(); });
    }

    // Those macOS recognised after all go back to it.
    void Review()
    {
        std::vector<IOHIDDeviceRef> read;
        {
            std::lock_guard lock(mutex);
            for (const auto& entry : devices) read.push_back(entry->device);
        }
        for (const auto device : read)
            if (Left(device)) Detach(device);
    }

    void Attach(IOHIDDeviceRef device)
    {
        @autoreleasepool
        {
            if (Left(device)) return;
            {
                std::lock_guard lock(mutex);
                for (const auto& known : devices)
                    if (known->device == device) return;
            }
            NSArray* elements = CFBridgingRelease(IOHIDDeviceCopyMatchingElements(device, nullptr, kIOHIDOptionsTypeNone));
            auto entry = std::make_unique<Device>();
            std::vector<IOHIDElementRef> read;
            for (id object in elements)
            {
                const auto element = (__bridge IOHIDElementRef)object;
                const auto type = IOHIDElementGetType(element);
                if (type != kIOHIDElementTypeInput_Misc && type != kIOHIDElementTypeInput_Button &&
                    type != kIOHIDElementTypeInput_Axis)
                    continue;
                const auto page = IOHIDElementGetUsagePage(element), usage = IOHIDElementGetUsage(element);
                if (!Useful(page, usage)) continue;
                entry->pad.Add(static_cast<std::uint16_t>(page), static_cast<std::uint16_t>(usage),
                               IOHIDElementGetLogicalMin(element), IOHIDElementGetLogicalMax(element),
                               IOHIDElementGetReportSize(element));
                read.push_back(element);
            }
            entry->pad.Ready();
            if (!entry->pad.Playable()) return;
            if (IOHIDDeviceOpen(device, kIOHIDOptionsTypeNone) != kIOReturnSuccess)
            {
                lunanx::LogRuntimeEvent("apple", "hid_gamepad", "open failed: " + Name(device));
                return;
            }
            entry->queue = IOHIDQueueCreate(kCFAllocatorDefault, device, 64, kIOHIDOptionsTypeNone);
            if (!entry->queue)
            {
                IOHIDDeviceClose(device, kIOHIDOptionsTypeNone);
                return;
            }
            entry->reader = this;
            entry->id = next_id++;
            entry->name = Name(device);
            entry->device = (IOHIDDeviceRef)CFRetain(device);
            for (const auto element : read)
            {
                IOHIDQueueAddElement(entry->queue, element);
                // Where the sticks are before they move.
                IOHIDValueRef value = nullptr;
                if (IOHIDDeviceGetValue(device, element, &value) == kIOReturnSuccess && value &&
                    IOHIDValueGetLength(value) <= static_cast<CFIndex>(sizeof(CFIndex)) && IOHIDValueGetTimeStamp(value) != 0)
                    Take(*entry, element, value);
            }
            entry->published = entry->pad.State();
            IOHIDQueueRegisterValueAvailableCallback(entry->queue, Arrived, entry.get());
            IOHIDQueueScheduleWithRunLoop(entry->queue, loop, kCFRunLoopDefaultMode);
            IOHIDQueueStart(entry->queue);
            lunanx::LogRuntimeEvent("apple", "hid_gamepad", "reading: " + entry->name);
            std::lock_guard lock(mutex);
            devices.push_back(std::move(entry));
        }
    }

    void Detach(IOHIDDeviceRef device)
    {
        std::unique_ptr<Device> gone;
        {
            std::lock_guard lock(mutex);
            for (auto entry = devices.begin(); entry != devices.end(); ++entry)
                if ((*entry)->device == device)
                {
                    gone = std::move(*entry);
                    devices.erase(entry);
                    break;
                }
        }
        if (gone) Close(*gone);
    }

    void Close(Device& entry)
    {
        IOHIDQueueStop(entry.queue);
        IOHIDQueueUnscheduleFromRunLoop(entry.queue, loop, kCFRunLoopDefaultMode);
        CFRelease(entry.queue);
        IOHIDDeviceClose(entry.device, kIOHIDOptionsTypeNone);
        CFRelease(entry.device);
    }

    static bool Take(Device& entry, IOHIDElementRef element, IOHIDValueRef value)
    {
        return entry.pad.Apply(static_cast<std::uint16_t>(IOHIDElementGetUsagePage(element)),
                               static_cast<std::uint16_t>(IOHIDElementGetUsage(element)), IOHIDValueGetIntegerValue(value));
    }

    // A report came: all it changed, then a single state for the game.
    static void Arrived(void* context, IOReturn, void*)
    {
        auto& entry = *static_cast<Device*>(context);
        bool changed = false;
        while (const auto value = IOHIDQueueCopyNextValueWithTimeout(entry.queue, 0))
        {
            if (IOHIDValueGetLength(value) <= static_cast<CFIndex>(sizeof(CFIndex)))
                changed = Take(entry, IOHIDValueGetElement(value), value) || changed;
            CFRelease(value);
        }
        if (!changed) return;
        auto& reader = *entry.reader;
        {
            std::lock_guard lock(reader.mutex);
            entry.published = entry.pad.State();
        }
        std::lock_guard lock(reader.listener_mutex);
        if (reader.listener) reader.listener(entry.id, entry.pad.State());
    }

    // The choice changed: those already there are looked at again.
    void Sort()
    {
        std::vector<std::unique_ptr<Device>> before;
        {
            std::lock_guard lock(mutex);
            before.swap(devices);
        }
        for (const auto& entry : before) Close(*entry);
        NSSet* connected = CFBridgingRelease(IOHIDManagerCopyDevices(manager));
        for (id device in connected) Attach((__bridge IOHIDDeviceRef)device);
    }

    void Run(const std::function<void()>& ready)
    {
        pthread_setname_np("Manette Directe : manette");
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
        loop = CFRunLoopGetCurrent();
        manager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
        @autoreleasepool
        {
            const auto kind = [](int usage) {
                return @{@kIOHIDDeviceUsagePageKey : @(kHIDPage_GenericDesktop), @kIOHIDDeviceUsageKey : @(usage)};
            };
            NSArray* kinds = @[kind(kHIDUsage_GD_GamePad), kind(kHIDUsage_GD_Joystick), kind(kHIDUsage_GD_MultiAxisController)];
            IOHIDManagerSetDeviceMatchingMultiple(manager, (__bridge CFArrayRef)kinds);
        }
        IOHIDManagerRegisterDeviceMatchingCallback(manager, [](void* context, IOReturn, void*, IOHIDDeviceRef device) {
            static_cast<Reader*>(context)->Arrive(device);
        }, this);
        IOHIDManagerRegisterDeviceRemovalCallback(manager, [](void* context, IOReturn, void*, IOHIDDeviceRef device) {
            static_cast<Reader*>(context)->Detach(device);
        }, this);
        IOHIDManagerScheduleWithRunLoop(manager, loop, kCFRunLoopDefaultMode);
        // macOS says it has a new controller: perhaps one of those read here.
        [NSNotificationCenter.defaultCenter addObserverForName:GCControllerDidConnectNotification object:nil queue:nil
                                                    usingBlock:^(NSNotification*) {
            CFRunLoopPerformBlock(loop, kCFRunLoopDefaultMode, ^{ Review(); });
            CFRunLoopWakeUp(loop);
        }];
        ready();
        // The manager keeps the loop alive, asleep until something happens.
        for (;;) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1e9, false);
    }
};

HidGamepads& HidGamepads::Shared()
{
    static HidGamepads* const shared = new HidGamepads;
    return *shared;
}

HidGamepads::HidGamepads() : reader_(std::make_shared<Reader>())
{
    dispatch_semaphore_t started = dispatch_semaphore_create(0);
    std::thread([reader = reader_, started] { reader->Run([started] { dispatch_semaphore_signal(started); }); }).detach();
    dispatch_semaphore_wait(started, DISPATCH_TIME_FOREVER);
}

void HidGamepads::ReadEvery(bool every)
{
    if (reader_->every.exchange(every) == every) return;
    const auto reader = reader_;
    CFRunLoopPerformBlock(reader->loop, kCFRunLoopDefaultMode, ^{ reader->Sort(); });
    CFRunLoopWakeUp(reader->loop);
}

std::vector<HidGamepads::Pad> HidGamepads::Connected() const
{
    std::lock_guard lock(reader_->mutex);
    std::vector<Pad> pads;
    for (const auto& device : reader_->devices) pads.push_back({device->id, device->name});
    return pads;
}

std::optional<GamepadState> HidGamepads::State(int id) const
{
    std::lock_guard lock(reader_->mutex);
    for (const auto& device : reader_->devices)
        if (device->id == id) return device->published;
    return std::nullopt;
}

void HidGamepads::Listen(Listener listener)
{
    std::lock_guard lock(reader_->listener_mutex);
    reader_->listener = std::move(listener);
}
} // namespace lunaone::apple
