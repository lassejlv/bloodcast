#import "Launcher.h"
#import <os/lock.h>

/** marks keystrokes bloodcast posts itself so the watcher skips them */
const int64_t snippetMarker = 0x62636173;

static CFMachPortRef tap;
static CFRunLoopRef tapLoop;
static NSTimer *retry;
static os_unfair_lock guard = OS_UNFAIR_LOCK_INIT;
/** keyword to snippet id, swapped whole under guard */
static NSDictionary<NSString *, NSString *> *keywords;
static BOOL wanted;

/** only touched on the watcher thread */
static NSMutableString *typed;
static BOOL fresh = YES;
static pid_t typedIn;

static const NSUInteger kept = 128;

static void forget(void) {
    [typed setString:@""];
    fresh = YES;
}

static NSUInteger characters(NSString *text) {
    __block NSUInteger count = 0;
    [text enumerateSubstringsInRange:NSMakeRange(0, text.length) options:NSStringEnumerationByComposedCharacterSequences
                          usingBlock:^(NSString *part, NSRange range, NSRange outer, BOOL *stop) { count++; }];
    return count;
}

/**
 * find the keyword the typed text ends with
 *
 * @param text recent typing in one app
 * @param start whether text begins at a word start
 * @param table keyword to snippet id
 *
 * @returns longest matching keyword, or nil
 */
NSString *snippetMatch(NSString *text, BOOL start, NSDictionary<NSString *, NSString *> *table) {
    NSString *best;
    NSCharacterSet *word = NSCharacterSet.alphanumericCharacterSet;
    for (NSString *keyword in table) {
        if (keyword.length > text.length || keyword.length <= best.length || ![text hasSuffix:keyword]) continue;
        // word keywords need a word start before them, symbol ones like ;addr don't
        if ([word characterIsMember:[keyword characterAtIndex:0]]) {
            NSUInteger at = text.length - keyword.length;
            if (at ? [word characterIsMember:[text characterAtIndex:at - 1]] : !start) continue;
        }
        best = keyword;
    }
    return best;
}

static void post(pid_t target, CGKeyCode key, CGEventFlags flags) {
    for (int i = 0; i < 2; i++) {
        CGEventRef e = CGEventCreateKeyboardEvent(NULL, key, i == 0);
        if (!e) return;
        CGEventSetFlags(e, flags);
        CGEventSetIntegerValueField(e, kCGEventSourceUserData, snippetMarker);
        CGEventPostToPid(target, e);
        CFRelease(e);
    }
}

static void found(NSString *keyword, NSString *id, NSString *chunk, pid_t target) {
    // the last keystroke is swallowed, so only erase what already reached the app
    NSUInteger erase = characters(keyword) - MIN(characters(keyword), characters(chunk));
    for (NSUInteger i = 0; i < erase; i++) post(target, kVK_Delete, 0);
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!app) return;
        [app.events addObject:@[@53, [NSString stringWithFormat:@"%@\t%@", id, keyword]]];
        [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint
            modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
    });
}

static CGEventRef heard(CGEventTapProxy proxy, CGEventType type, CGEventRef event, void *info) {
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        if (tap && wanted) CGEventTapEnable(tap, true);
        return event;
    }
    if (type != kCGEventKeyDown) {
        forget();
        return event;
    }
    if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) == snippetMarker) return event;
    pid_t target = (pid_t)CGEventGetIntegerValueField(event, kCGEventTargetUnixProcessID);
    if (target != typedIn) {
        forget();
        typedIn = target;
    }
    if (target == getpid()) return event;
    if (CGEventGetFlags(event) & (kCGEventFlagMaskCommand | kCGEventFlagMaskControl)) {
        forget();
        return event;
    }
    if (CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode) == kVK_Delete) {
        if (typed.length) [typed deleteCharactersInRange:[typed rangeOfComposedCharacterSequenceAtIndex:typed.length - 1]];
        return event;
    }
    UniChar buffer[8];
    UniCharCount count = 0;
    CGEventKeyboardGetUnicodeString(event, 8, &count, buffer);
    // return, tab, escape, arrows and function keys end the word
    if (!count || buffer[0] < 0x20 || buffer[0] == 0x7f || (buffer[0] >= 0xF700 && buffer[0] <= 0xF8FF)) {
        forget();
        return event;
    }
    NSString *chunk = [NSString stringWithCharacters:buffer length:count];
    [typed appendString:chunk];
    if (typed.length > kept) {
        [typed deleteCharactersInRange:NSMakeRange(0, typed.length - kept)];
        fresh = NO;
    }
    os_unfair_lock_lock(&guard);
    NSDictionary *table = keywords;
    os_unfair_lock_unlock(&guard);
    NSString *keyword = snippetMatch(typed, fresh, table);
    if (!keyword) return event;
    found(keyword, table[keyword], chunk, target);
    forget();
    return NULL;
}

static void watch(void) {
    if (tap || !AXIsProcessTrusted()) return;
    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventLeftMouseDown) |
        CGEventMaskBit(kCGEventRightMouseDown) | CGEventMaskBit(kCGEventOtherMouseDown);
    // an active tap uses the accessibility access bloodcast already has, a listen only one would need input monitoring
    tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, heard, NULL);
    if (!tap) return;
    typed = [NSMutableString new];
    CFMachPortRef port = tap;
    // its own thread, so a busy launcher never delays typing in other apps
    NSThread *thread = [[NSThread alloc] initWithBlock:^{
        CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(NULL, port, 0);
        tapLoop = CFRunLoopGetCurrent();
        CFRunLoopAddSource(tapLoop, source, kCFRunLoopCommonModes);
        CFRelease(source);
        CGEventTapEnable(port, wanted);
        CFRunLoopRun();
    }];
    thread.name = @"Snippet keywords";
    thread.qualityOfService = NSQualityOfServiceUserInteractive;
    [thread start];
}

void bc_snippets(uint32_t on, const uint8_t *data, size_t len) {
    @autoreleasepool {
        NSMutableDictionary *table = [NSMutableDictionary new];
        for (NSString *line in [str(data, len) componentsSeparatedByString:@"\n"]) {
            NSArray *parts = [line componentsSeparatedByString:@"\t"];
            if (parts.count == 2 && [parts[1] length]) table[parts[1]] = parts[0];
        }
        os_unfair_lock_lock(&guard);
        keywords = table.copy;
        os_unfair_lock_unlock(&guard);
        wanted = on && table.count;
        if (wanted) watch();
        if (tap) CGEventTapEnable(tap, wanted);
        [retry invalidate];
        retry = nil;
        // accessibility can be granted later, so keep trying while it's wanted
        if (wanted && !tap) retry = [NSTimer scheduledTimerWithTimeInterval:5 repeats:YES block:^(NSTimer *timer) {
            watch();
            if (tap) {
                CGEventTapEnable(tap, wanted);
                [timer invalidate];
                retry = nil;
            }
        }];
    }
}

void stopSnippets(void) {
    [retry invalidate];
    retry = nil;
    wanted = NO;
    if (!tap) return;
    CGEventTapEnable(tap, false);
    CFMachPortInvalidate(tap);
    if (tapLoop) CFRunLoopStop(tapLoop);
    CFRelease(tap);
    tap = NULL;
    tapLoop = NULL;
}
