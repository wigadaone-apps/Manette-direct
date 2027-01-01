// Le gestionnaire HID dit-il qui est là sans être ouvert ?
#import <Foundation/Foundation.h>
#import <IOKit/hid/IOHIDLib.h>
static int vus = 0;
static void la(void* c, IOReturn r, void* s, IOHIDDeviceRef d) {
    ++vus;
    NSArray* e = CFBridgingRelease(IOHIDDeviceCopyMatchingElements(d, NULL, 0));
    IOReturn o = IOHIDDeviceOpen(d, 0);
    printf("vu : %s (page %d, usage %d), %lu éléments, ouverture %x\n", [(__bridge id)IOHIDDeviceGetProperty(d, CFSTR(kIOHIDProductKey)) description].UTF8String,
        [(__bridge NSNumber*)IOHIDDeviceGetProperty(d, CFSTR(kIOHIDPrimaryUsagePageKey)) intValue], [(__bridge NSNumber*)IOHIDDeviceGetProperty(d, CFSTR(kIOHIDPrimaryUsageKey)) intValue], (unsigned long)e.count, o);
}
int main(void) { @autoreleasepool {
    IOHIDManagerRef m = IOHIDManagerCreate(NULL, 0);
    IOHIDManagerSetDeviceMatching(m, NULL);
    IOHIDManagerRegisterDeviceMatchingCallback(m, la, NULL);
    IOHIDManagerScheduleWithRunLoop(m, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 2, false);
    printf("SANS OUVERTURE : %d appareils annoncés\n", vus);
} return 0; }
