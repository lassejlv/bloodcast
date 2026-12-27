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

static inline NSArray<NSString *> *shortcutKeys(NSEvent *event) {
    NSEventModifierFlags shift = event.modifierFlags & NSEventModifierFlagShift;
    NSEventModifierFlags command = event.modifierFlags & NSEventModifierFlagCommand;
    NSString *plain = shortcutKey(event);
    NSString *typed = [event charactersByApplyingModifiers:command | shift].lowercaseString ?: plain;
    // Command hides the shifted symbol on most layouts. Layouts with their own Command keys must not match their base ones.
    if (![plain isEqual:[event charactersByApplyingModifiers:0].lowercaseString]) return @[plain, typed];
    return @[plain, typed, [event charactersByApplyingModifiers:shift].lowercaseString ?: plain];
}
