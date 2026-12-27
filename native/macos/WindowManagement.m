#import "Launcher.h"
#include <dlfcn.h>

static id attribute(AXUIElementRef element, CFStringRef name) {
    CFTypeRef value = NULL;
    if (!element || AXUIElementCopyAttributeValue(element, name, &value) != kAXErrorSuccess) return nil;
    return CFBridgingRelease(value);
}

static id focused(CFStringRef name) {
    NSRunningApplication *target = app.shown ? app.previous : NSWorkspace.sharedWorkspace.frontmostApplication;
    if (!target || target.terminated || target.processIdentifier == NSProcessInfo.processInfo.processIdentifier) return nil;
    AXUIElementRef process = AXUIElementCreateApplication(target.processIdentifier);
    AXUIElementSetMessagingTimeout(process, 0.3);
    id value = attribute(process, name);
    CFRelease(process);
    return value;
}

static NSString *fieldText(NSString *text) {
    if (!text.length) return @"";
    return [[text componentsSeparatedByCharactersInSet:NSCharacterSet.controlCharacterSet] componentsJoinedByString:@" "];
}

uint32_t bc_targets(uint8_t *out, size_t cap) {
    @autoreleasepool {
        app.targets = [NSMutableArray new];
        NSMutableArray *running = [NSWorkspace.sharedWorkspace.runningApplications mutableCopy];
        NSRunningApplication *front = app.previous ?: NSWorkspace.sharedWorkspace.frontmostApplication;
        if (front && [running containsObject:front]) {
            [running removeObject:front];
            [running insertObject:front atIndex:0];
        }
        BOOL accessible = AXIsProcessTrusted();
        CFAbsoluteTime deadline = CFAbsoluteTimeGetCurrent() + 0.35;
        size_t used = 0;
        for (NSRunningApplication *process in running) {
            if (process.activationPolicy != NSApplicationActivationPolicyRegular || process.terminated ||
                process.processIdentifier == getpid() || process.processIdentifier <= 0) continue;
            NSString *name = fieldText(process.localizedName);
            if (!name.length) continue;
            NSArray *windows = nil;
            if (accessible && CFAbsoluteTimeGetCurrent() < deadline) {
                AXUIElementRef element = AXUIElementCreateApplication(process.processIdentifier);
                AXUIElementSetMessagingTimeout(element, 0.05);
                windows = attribute(element, kAXWindowsAttribute);
                CFRelease(element);
            }
            for (id window in windows.count ? windows : @[NSNull.null]) {
                if (app.targets.count >= 512) return (uint32_t)used;
                NSString *title = nil;
                NSString *kind = @"Application";
                if (window != NSNull.null) {
                    if (CFAbsoluteTimeGetCurrent() >= deadline) break;
                    AXUIElementRef w = (__bridge AXUIElementRef)window;
                    AXUIElementSetMessagingTimeout(w, 0.05);
                    title = fieldText(attribute(w, kAXTitleAttribute));
                    kind = [attribute(w, kAXMinimizedAttribute) boolValue] ? @"Minimized" : @"Window";
                }
                if (!title.length) title = name;
                NSString *line = [NSString stringWithFormat:@"%@\t%@\t%@\t%@\n", title,
                    [title isEqualToString:name] ? @"" : name, fieldText(process.bundleURL.path), kind];
                NSData *bytes = [line dataUsingEncoding:NSUTF8StringEncoding];
                if (bytes.length > cap - used) break;
                [bytes getBytes:out + used length:bytes.length];
                used += bytes.length;
                [app.targets addObject:@[process,window]];
            }
        }
        return (uint32_t)used;
    }
}

uint32_t bc_focus(uint32_t index) {
    @autoreleasepool {
        if (index >= app.targets.count) return 0;
        NSRunningApplication *process = app.targets[index][0];
        id window = app.targets[index][1];
        if (process.terminated) return 0;
        if (window != NSNull.null) {
            AXUIElementRef w = (__bridge AXUIElementRef)window;
            pid_t pid = 0;
            if (AXUIElementGetPid(w, &pid) != kAXErrorSuccess || pid != process.processIdentifier ||
                !attribute(w, kAXRoleAttribute)) return 0;
            if ([attribute(w, kAXMinimizedAttribute) boolValue] &&
                AXUIElementSetAttributeValue(w, kAXMinimizedAttribute, kCFBooleanFalse) != kAXErrorSuccess) return 0;
            AXUIElementSetAttributeValue(w, kAXMainAttribute, kCFBooleanTrue);
            if (AXUIElementPerformAction(w, kAXRaiseAction) != kAXErrorSuccess) return 0;
        }
        if (process.hidden) [process unhide];
        [NSApp yieldActivationToApplication:process];
        return process.active || [process activateFromApplication:NSRunningApplication.currentApplication options:0];
    }
}

static CGRect screenRect(NSScreen *screen) {
    CGRect bounds = screen.visibleFrame;
    bounds.origin.y = NSMaxY(NSScreen.screens.firstObject.frame) - CGRectGetMaxY(bounds);
    return bounds;
}

static BOOL setAX(AXUIElementRef w, CFStringRef name, AXValueType type, const void *data) {
    AXValueRef value = AXValueCreate(type, data);
    if (!value) return NO;
    BOOL ok = AXUIElementSetAttributeValue(w, name, value) == kAXErrorSuccess;
    CFRelease(value);
    return ok;
}

uint32_t bc_window(uint32_t action) {
    @autoreleasepool {
        if (!AXIsProcessTrusted()) return 4;
        id owner = focused(kAXFocusedWindowAttribute);
        if (!owner) return 0;
        AXUIElementRef w = (__bridge AXUIElementRef)owner;
        CGRect old = CGRectZero;
        id pos = attribute(w, kAXPositionAttribute);
        id size = attribute(w, kAXSizeAttribute);
        if (!pos || !size || !AXValueGetValue((__bridge AXValueRef)pos, kAXValueCGPointType, &old.origin)
            || !AXValueGetValue((__bridge AXValueRef)size, kAXValueCGSizeType, &old.size)) return 3;
        static NSMapTable *saved;
        if (!saved) saved = [NSMapTable strongToStrongObjectsMapTable];
        NSArray<NSScreen *> *screens = NSScreen.screens;
        if (!screens.count) return 0;
        NSUInteger current = 0;
        CGFloat area = 0;
        for (NSUInteger i = 0; i < screens.count; i++) {
            CGRect shared = CGRectIntersection(old, screenRect(screens[i]));
            CGFloat n = shared.size.width * shared.size.height;
            if (n > area) { area = n; current = i; }
        }
        CGRect frame = screenRect(screens[current]);
        CGRect target = frame;
        switch (action) {
            case 1: case 2: case 5: case 6: case 7: case 8:
                target.size.width = floor(frame.size.width / 2);
                if (!(action & 1)) target.origin.x = CGRectGetMaxX(frame) - target.size.width;
                if (action >= 5) {
                    target.size.height = floor(frame.size.height / 2);
                    if (action >= 7) target.origin.y = CGRectGetMaxY(frame) - target.size.height;
                }
                break;
            case 3: case 4:
                target.size.height = floor(frame.size.height / 2);
                if (action == 4) target.origin.y = CGRectGetMaxY(frame) - target.size.height;
                break;
            case 9: break;
            case 10:
                target.size = old.size;
                target.origin.x += floor((frame.size.width - old.size.width) / 2);
                target.origin.y += floor((frame.size.height - old.size.height) / 2);
                break;
            case 11:
                if (![saved objectForKey:owner]) return 3;
                target = [[saved objectForKey:owner] rectValue];
                break;
            case 12: case 13: {
                if (screens.count == 1) return 3;
                CGRect next = screenRect(screens[(current + (action == 12 ? 1 : screens.count - 1)) % screens.count]);
                target.size = CGSizeMake(MIN(next.size.width, old.size.width), MIN(next.size.height, old.size.height));
                target.origin.x = next.origin.x + MIN(MAX(old.origin.x - frame.origin.x, 0), next.size.width - target.size.width);
                target.origin.y = next.origin.y + MIN(MAX(old.origin.y - frame.origin.y, 0), next.size.height - target.size.height);
                break;
            }
            case 14: case 15: case 16:
                target.size.width = floor(frame.size.width / 3);
                target.origin.x += (action - 14) * target.size.width;
                break;
            default: return 3;
        }
        if (action != 10 && !setAX(w, kAXSizeAttribute, kAXValueCGSizeType, &target.size)) return 3;
        if (!setAX(w, kAXPositionAttribute, kAXValueCGPointType, &target.origin)) {
            setAX(w, kAXSizeAttribute, kAXValueCGSizeType, &old.size);
            return 3;
        }
        if (action != 10) setAX(w, kAXSizeAttribute, kAXValueCGSizeType, &target.size);
        if (action == 11) [saved removeObjectForKey:owner];
        else if (![saved objectForKey:owner]) {
            if (saved.count >= 64) [saved removeAllObjects];
            [saved setObject:[NSValue valueWithRect:old] forKey:owner];
        }
        return 1;
    }
}

// Only Windows needs it. The Mac app has the Assistant for this.
uint32_t bc_helper(const uint8_t *name, size_t nlen, const uint8_t *input, size_t len, uint8_t *output, size_t cap) {
    (void)name; (void)nlen; (void)input; (void)len; (void)output; (void)cap;
    return 2;
}

uint32_t bc_lock(void) {
    static void (*lock)(void);
    if (!lock) {
        void *login = dlopen("/System/Library/PrivateFrameworks/login.framework/Versions/Current/login", RTLD_LAZY);
        if (login) lock = (void (*)(void))dlsym(login, "SACLockScreenImmediate");
    }
    if (!lock) return 0;
    lock();
    return 1;
}

/**
 * ask running copies of an app to quit, without needing automation consent
 *
 * @param path app bundle path
 *
 * @returns how many copies were asked
 */
uint32_t bc_quit(const uint8_t *path, size_t len) {
    @autoreleasepool {
        NSString *bundle = str(path, len).stringByStandardizingPath;
        uint32_t asked = 0;
        for (NSRunningApplication *running in NSWorkspace.sharedWorkspace.runningApplications)
            if ([running.bundleURL.path.stringByStandardizingPath isEqual:bundle] && [running terminate]) asked++;
        return asked;
    }
}

uint32_t bc_zone_short(const uint8_t *name, size_t len, int64_t time, uint8_t *data, size_t cap) {
    @autoreleasepool {
        NSTimeZone *zone = len ? [NSTimeZone timeZoneWithName:str(name, len)] : NSTimeZone.localTimeZone;
        NSDate *date = [NSDate dateWithTimeIntervalSince1970:time];
        NSTimeZoneNameStyle style = [zone isDaylightSavingTimeForDate:date] ? NSTimeZoneNameStyleShortDaylightSaving : NSTimeZoneNameStyleShortStandard;
        NSString *best = nil;
        for (NSString *locale in @[@"en_US", @"en_150", @"en_AU", @"en_IN", @"en_ZA"]) {
            NSString *shown = [zone localizedName:style locale:[NSLocale localeWithLocaleIdentifier:locale]];
            if (!best) best = shown;
            if ([best isEqual:@"GMT+0"]) break;
            if (shown.length && !([shown hasPrefix:@"GMT"] && shown.length > 3)) { best = shown; break; }
        }
        if ([best isEqual:@"GMT+0"]) best = @"GMT";
        NSData *text = [best dataUsingEncoding:NSUTF8StringEncoding];
        if (!text.length || text.length > cap) return 0;
        memcpy(data, text.bytes, text.length);
        return (uint32_t)text.length;
    }
}

uint32_t bc_zone(const uint8_t *name, size_t len, int64_t time) {
    @autoreleasepool {
        NSTimeZone *zone = [NSTimeZone timeZoneWithName:str(name, len)];
        if (!zone) return 0;
        return (uint32_t)([zone secondsFromGMTForDate:[NSDate dateWithTimeIntervalSince1970:time]] + 100000);
    }
}
