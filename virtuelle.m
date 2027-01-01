// Une manette virtuelle, pour voir ce que macOS en fait.
#import <AppKit/AppKit.h>
#import <GameController/GameController.h>
#import <IOKit/hid/IOHIDLib.h>
#import <IOKit/hidsystem/IOHIDUserDevice.h>
#include <mach/mach_time.h>

static const uint8_t descripteur[] = {
    0x05,0x01, 0x09,0x05, 0xA1,0x01, 0x85,0x01,
    0x05,0x01, 0x09,0x39, 0x15,0x00, 0x25,0x07, 0x35,0x00, 0x46,0x3B,0x01, 0x65,0x14, 0x75,0x04, 0x95,0x01, 0x81,0x42,
    0x45,0x00, 0x65,0x00, 0x75,0x04, 0x95,0x01, 0x81,0x03,
    0x05,0x01, 0x09,0x30, 0x09,0x31, 0x09,0x32, 0x09,0x35, 0x15,0x00, 0x26,0xFF,0x00, 0x75,0x08, 0x95,0x04, 0x81,0x02,
    0x05,0x02, 0x09,0xC4, 0x09,0xC5, 0x95,0x02, 0x81,0x02,
    0x05,0x09, 0x19,0x01, 0x29,0x0F, 0x25,0x01, 0x75,0x01, 0x95,0x0F, 0x81,0x02, 0x95,0x01, 0x81,0x03,
    0xC0};

static IOHIDUserDeviceRef creer(int produit, NSString* nom)
{
    NSDictionary* p = @{@kIOHIDReportDescriptorKey : [NSData dataWithBytes:descripteur length:sizeof descripteur],
        @kIOHIDVendorIDKey : @0x2dc8, @kIOHIDProductIDKey : @(produit), @kIOHIDProductKey : nom,
        @kIOHIDManufacturerKey : @"8BitDo", @kIOHIDTransportKey : @"Bluetooth", @kIOHIDVersionNumberKey : @0x0100,
        @kIOHIDSerialNumberKey : @"E4-17-D8-00-00-01", @kIOHIDPrimaryUsagePageKey : @1, @kIOHIDPrimaryUsageKey : @5};
    IOHIDUserDeviceRef d = IOHIDUserDeviceCreateWithProperties(kCFAllocatorDefault, (__bridge CFDictionaryRef)p, 0);
    printf("%s : %s\n", nom.UTF8String, d ? "créée" : "refusée");
    if (d) { IOHIDUserDeviceSetDispatchQueue(d, dispatch_get_main_queue()); IOHIDUserDeviceSetCancelHandler(d, ^{}); IOHIDUserDeviceActivate(d); }
    return d;
}

static void montrer(const char* moment)
{
    printf("== %s\n", moment);
    for (GCController* c in GCController.controllers) {
        printf("GC: vendeur=%s categorie=%s etendue=%d\n", c.vendorName.UTF8String, c.productCategory.UTF8String, c.extendedGamepad != nil);
        for (NSString* nom in [c.physicalInputProfile.elements.allKeys sortedArrayUsingSelector:@selector(compare:)])
            printf("   %s\n", nom.UTF8String);
    }
    fflush(stdout);
}

static void etat(const char* quoi)
{
    for (GCController* c in GCController.controllers) {
        GCExtendedGamepad* g = c.extendedGamepad;
        if (!g) continue;
        NSMutableArray* m = [NSMutableArray array];
#define B(x, n) if (x.isPressed) [m addObject:@n]
        B(g.buttonA,"A"); B(g.buttonB,"B"); B(g.buttonX,"X"); B(g.buttonY,"Y"); B(g.leftShoulder,"LB"); B(g.rightShoulder,"RB");
        B(g.leftTrigger,"LT"); B(g.rightTrigger,"RT"); B(g.buttonMenu,"Menu"); B(g.buttonOptions,"Options"); B(g.buttonHome,"Home");
        B(g.leftThumbstickButton,"L3"); B(g.rightThumbstickButton,"R3"); B(g.dpad.up,"haut"); B(g.dpad.right,"droite"); B(g.dpad.down,"bas"); B(g.dpad.left,"gauche");
        printf("%-10s -> [%s] LT=%.2f RT=%.2f g=(%.2f,%.2f) d=(%.2f,%.2f)\n", quoi, [m componentsJoinedByString:@" "].UTF8String,
            g.leftTrigger.value, g.rightTrigger.value, g.leftThumbstick.xAxis.value, g.leftThumbstick.yAxis.value, g.rightThumbstick.xAxis.value, g.rightThumbstick.yAxis.value);
    }
    fflush(stdout);
}

static void envoyer(IOHIDUserDeviceRef d, uint8_t chapeau, uint8_t x, uint8_t y, uint8_t z, uint8_t rz, uint8_t rt, uint8_t lt, uint16_t boutons)
{
    uint8_t r[] = {1, chapeau, x, y, z, rz, rt, lt, (uint8_t)boutons, (uint8_t)(boutons >> 8)};
    IOReturn e = IOHIDUserDeviceHandleReportWithTimeStamp(d, mach_absolute_time(), r, sizeof r);
    if (e) printf("envoi refusé %x\n", e);
}

static void attendre(double s) { [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:s]]; }

int main(void)
{
    @autoreleasepool {
        setvbuf(stdout, NULL, _IOLBF, 0);
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp finishLaunching];
        GCController.shouldMonitorBackgroundEvents = YES;
        [NSNotificationCenter.defaultCenter addObserverForName:GCControllerDidConnectNotification object:nil queue:nil
            usingBlock:^(NSNotification* n) { GCController* c = n.object; printf("connectée: %s (%s)\n", c.vendorName.UTF8String, c.productCategory.UTF8String); }];
        montrer("avant");
        IOHIDUserDeviceRef d = creer(0x202f, @"8BitDo Ultimate 3 Controller");
        if (!d) return 3;
        IOHIDManagerRef m = IOHIDManagerCreate(kCFAllocatorDefault, 0);
        IOHIDManagerSetDeviceMatching(m, NULL);
        IOHIDManagerOpen(m, 0);
        for (int i = 0; i < 12; ++i) {
            attendre(.1);
            NSSet* s = CFBridgingRelease(IOHIDManagerCopyDevices(m));
            for (id o in s) {
                IOHIDDeviceRef h = (__bridge IOHIDDeviceRef)o;
                NSString* nom = (__bridge NSString*)IOHIDDeviceGetProperty(h, CFSTR(kIOHIDProductKey));
                if ([nom hasPrefix:@"8BitDo"]) printf("%d00 ms: HID %s, reconnue par Game Controller: %d\n", i + 1, nom.UTF8String, [GCController supportsHIDDevice:h]);
            }
        }
        montrer("après");
        envoyer(d, 8, 128, 128, 128, 128, 0, 0, 0); attendre(.3); etat("repos");
        const char* noms[] = {"1 A","2 B","3 C","4 X","5 Y","6 Z","7 LB","8 RB","9 LT","10 RT","11 View","12 Menu","13 Guide","14 L3","15 R3"};
        for (int i = 0; i < 15; ++i) { envoyer(d, 8, 128, 128, 128, 128, 0, 0, 1 << i); attendre(.12); etat(noms[i]); }
        for (int i = 0; i < 8; i += 2) { envoyer(d, i, 128, 128, 128, 128, 0, 0, 0); attendre(.12); etat("chapeau"); }
        envoyer(d, 8, 255, 128, 128, 128, 0, 0, 0); attendre(.12); etat("X max");
        envoyer(d, 8, 128, 255, 128, 128, 0, 0, 0); attendre(.12); etat("Y max");
        envoyer(d, 8, 128, 128, 255, 128, 0, 0, 0); attendre(.12); etat("Z max");
        envoyer(d, 8, 128, 128, 128, 255, 0, 0, 0); attendre(.12); etat("Rz max");
        envoyer(d, 8, 128, 128, 128, 128, 255, 0, 0); attendre(.12); etat("C4 max");
        envoyer(d, 8, 128, 128, 128, 128, 0, 255, 0); attendre(.12); etat("C5 max");
        envoyer(d, 8, 128, 128, 128, 128, 0, 0, 0); attendre(.12); etat("repos");
        IOHIDUserDeviceCancel(d);
        attendre(1);
        montrer("après retrait");
    }
    return 0;
}
