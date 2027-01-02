#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>

static inline NSEventModifierFlags shortcutModifiers(NSEvent *event) {
    return event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                                  NSEventModifierFlagOption | NSEventModifierFlagShift);
}

// Some non-Latin layouts have no Command layer. Respect the user's ASCII layout in that case.
static inline NSString *asciiShortcutKey(unsigned short code) {
    id source = CFBridgingRelease(TISCopyCurrentASCIICapableKeyboardLayoutInputSource());
    if (!source) return nil;
    NSData *data = (__bridge NSData *)TISGetInputSourceProperty((__bridge TISInputSourceRef)source,
                                                               kTISPropertyUnicodeKeyLayoutData);
    if (!data.length) return nil;
    UInt32 dead = 0;
    UniChar chars[8];
    UniCharCount length = 0;
    OSStatus result = UCKeyTranslate(data.bytes, code, kUCKeyActionDown, cmdKey >> 8, LMGetKbdType(),
                                     kUCKeyTranslateNoDeadKeysMask, &dead, 8, &length, chars);
    if (result != noErr || length != 1 || chars[0] > 127) return nil;
    return [NSString stringWithCharacters:chars length:length];
}

static inline NSString *shortcutKey(NSEvent *event) {
    NSEventModifierFlags command = event.modifierFlags & NSEventModifierFlagCommand;
    NSString *key = [event charactersByApplyingModifiers:command] ?: event.charactersIgnoringModifiers ?: @"";
    if (command && key.length == 1 && [key characterAtIndex:0] > 127 &&
        [NSCharacterSet.letterCharacterSet characterIsMember:[key characterAtIndex:0]] &&
        [key isEqual:[event charactersByApplyingModifiers:0]]) {
        id layout = CFBridgingRelease(TISCopyCurrentKeyboardLayoutInputSource());
        if (layout && TISGetInputSourceProperty((__bridge TISInputSourceRef)layout, kTISPropertyInputSourceIsASCIICapable) == kCFBooleanFalse)
            key = asciiShortcutKey(event.keyCode) ?: key;
    }
    return key.lowercaseString;
}

static inline NSData *currentLayout(void) {
    id source = CFBridgingRelease(TISCopyCurrentKeyboardLayoutInputSource());
    return source ? (__bridge NSData *)TISGetInputSourceProperty((__bridge TISInputSourceRef)source, kTISPropertyUnicodeKeyLayoutData) : nil;
}

// The key that types a character without modifiers, or -1. The main keys come before the keypad.
static inline NSInteger keyCodeTyping(NSData *layout, uint32_t character) {
    if (!layout.length || character > 0xFFFF) return -1;
    NSString *wanted = [NSString stringWithFormat:@"%C", (UniChar)character].lowercaseString;
    for (UInt16 code = 0; code < 128; code++) {
        UInt32 dead = 0;
        UniChar chars[8];
        UniCharCount length = 0;
        if (UCKeyTranslate(layout.bytes, code, kUCKeyActionDown, 0, LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask,
                           &dead, 8, &length, chars) != noErr || !length) continue;
        if ([wanted isEqual:[NSString stringWithCharacters:chars length:length].lowercaseString]) return code;
    }
    return -1;
}

// A pressed shortcut the way it would be typed, such as Ctrl+. or nil when it can't be one. Shortcuts with only
// Command stay with the launcher, which uses them for editing and its own actions, unless `command` allows them.
static inline NSString *pressedShortcut(NSEvent *event, BOOL command) {
    NSEventModifierFlags held = shortcutModifiers(event);
    NSEventModifierFlags needed = NSEventModifierFlagControl | NSEventModifierFlagOption | (command ? NSEventModifierFlagCommand : 0);
    if (!(held & needed)) return nil;
    NSString *key = event.keyCode == kVK_Space ? @" " : [event charactersByApplyingModifiers:0];
    if (key.length != 1) return nil;
    unichar character = [key characterAtIndex:0];
    switch (character) {
        case NSLeftArrowFunctionKey: key = @"Left"; break;
        case NSRightArrowFunctionKey: key = @"Right"; break;
        case NSDownArrowFunctionKey: key = @"Down"; break;
        case NSUpArrowFunctionKey: key = @"Up"; break;
        case ' ': key = @"Space"; break;
        default:
            if (character <= ' ' || character == 0x7F || (character >= 0xF700 && character <= 0xF8FF)) return nil;
            key = key.uppercaseString;
    }
    return [NSString stringWithFormat:@"%@%@%@%@%@", held & NSEventModifierFlagControl ? @"Ctrl+" : @"",
            held & NSEventModifierFlagOption ? @"Option+" : @"", held & NSEventModifierFlagShift ? @"Shift+" : @"",
            held & NSEventModifierFlagCommand ? @"Cmd+" : @"", key];
}

static inline NSArray<NSString *> *shortcutKeys(NSEvent *event) {
    NSEventModifierFlags shift = event.modifierFlags & NSEventModifierFlagShift;
    NSEventModifierFlags command = event.modifierFlags & NSEventModifierFlagCommand;
    NSString *plain = shortcutKey(event);
    NSString *typed = [event charactersByApplyingModifiers:command | shift].lowercaseString ?: plain;
    // Command hides the shifted symbol on most layouts. Layouts with their own Command keys must not match their base ones.
    if (![plain isEqual:[event charactersByApplyingModifiers:0].lowercaseString]) return @[plain, typed];
    return @[plain, typed, [event charactersByApplyingModifiers:shift].lowercaseString ?: plain];
}
