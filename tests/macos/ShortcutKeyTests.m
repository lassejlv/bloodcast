#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#import "../../native/macos/ShortcutKey.h"

// NSEvent uses the active input source. Translate against a named layout without switching it.
@interface LayoutEvent : NSObject
@property NSData *layout;
@property unsigned short keyCode;
@property NSEventModifierFlags modifierFlags;
@end

@implementation LayoutEvent
- (NSString *)charactersByApplyingModifiers:(NSEventModifierFlags)flags {
    UInt32 dead = 0;
    UniChar chars[8];
    UniCharCount length = 0;
    UInt32 modifiers = (flags & NSEventModifierFlagCommand ? cmdKey : 0) | (flags & NSEventModifierFlagShift ? shiftKey : 0) |
                       (flags & NSEventModifierFlagControl ? controlKey : 0) | (flags & NSEventModifierFlagOption ? optionKey : 0);
    OSStatus result = UCKeyTranslate(_layout.bytes, _keyCode, kUCKeyActionDown, modifiers >> 8,
                                     LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask,
                                     &dead, 8, &length, chars);
    if (result != noErr) return nil;
    return [NSString stringWithCharacters:chars length:length];
}
- (NSString *)charactersIgnoringModifiers { return [self charactersByApplyingModifiers:0]; }
@end

static NSEvent *layoutEvent(NSString *layout, unsigned short code, NSEventModifierFlags flags) {
    NSString *sourceID = [@"com.apple.keylayout." stringByAppendingString:layout];
    NSDictionary *filter = @{(__bridge NSString *)kTISPropertyInputSourceID: sourceID};
    NSArray *sources = CFBridgingRelease(TISCreateInputSourceList((__bridge CFDictionaryRef)filter, true));
    LayoutEvent *event = [LayoutEvent new];
    if (sources.count) {
        event.layout = (__bridge NSData *)TISGetInputSourceProperty((__bridge TISInputSourceRef)sources.firstObject,
                                                                     kTISPropertyUnicodeKeyLayoutData);
    }
    if (!event.layout.length) { NSLog(@"Missing layout %@", sourceID); exit(1); }
    event.keyCode = code;
    event.modifierFlags = flags;
    return (NSEvent *)event;
}

static void expectShortcut(NSString *layout, unsigned short code, NSEventModifierFlags flags, NSString *expected) {
    // #given
    NSEvent *event = layoutEvent(layout, code, flags);

    // #when
    NSString *key = shortcutKey(event);

    // #then
    if (![key isEqual:expected]) {
        NSLog(@"%@ key %hu flags %lu produced %@, expected %@", layout, code, (unsigned long)flags, key, expected);
        exit(1);
    }
}

static void expectMatch(NSString *layout, unsigned short code, NSEventModifierFlags flags, NSString *key, BOOL expected) {
    // #given
    NSEvent *event = layoutEvent(layout, code, flags);

    // #when
    NSArray<NSString *> *keys = shortcutKeys(event);

    // #then
    if ([keys containsObject:key] != expected) {
        NSLog(@"%@ key %hu flags %lu matches %@, expected %@ to %@", layout, code, (unsigned long)flags,
              [keys componentsJoinedByString:@" "], key, expected ? @"match" : @"be ignored");
        exit(1);
    }
}

static void expectPressed(NSString *layout, unsigned short code, NSEventModifierFlags flags, BOOL command, NSString *expected) {
    // #given
    NSEvent *event = layoutEvent(layout, code, flags);

    // #when
    NSString *pressed = pressedShortcut(event, command);

    // #then
    if (pressed != expected && ![pressed isEqual:expected]) {
        NSLog(@"%@ key %hu flags %lu pressed %@, expected %@", layout, code, (unsigned long)flags, pressed, expected);
        exit(1);
    }
}

static void expectKey(NSString *layout, uint32_t character, NSInteger expected) {
    // #given
    LayoutEvent *event = (LayoutEvent *)layoutEvent(layout, 0, 0);

    // #when
    NSInteger code = keyCodeTyping(event.layout, character);

    // #then
    if (code != expected) {
        NSLog(@"%@ types %C with key %ld, expected %ld", layout, (unichar)character, (long)code, (long)expected);
        exit(1);
    }
}

int main(void) {
    @autoreleasepool {
        NSEventModifierFlags control = NSEventModifierFlagControl, option = NSEventModifierFlagOption;
        expectPressed(@"Danish", kVK_ANSI_Period, control, NO, @"Ctrl+.");
        expectPressed(@"US", kVK_ANSI_Period, control, NO, @"Ctrl+.");
        expectPressed(@"Danish", kVK_ANSI_Minus, control, NO, @"Ctrl++");
        expectPressed(@"Danish", kVK_ANSI_LeftBracket, control | option, NO, @"Ctrl+Option+Å");
        expectPressed(@"Danish", kVK_ANSI_Period, control | NSEventModifierFlagShift, NO, @"Ctrl+Shift+.");
        expectPressed(@"Danish", kVK_ANSI_Period, NSEventModifierFlagCommand, NO, nil);
        expectPressed(@"Danish", kVK_ANSI_Period, 0, NO, nil);
        expectPressed(@"Danish", kVK_Return, control, NO, nil);
        expectPressed(@"Danish", kVK_Delete, option, NO, nil);
        expectPressed(@"US", kVK_Space, control | NSEventModifierFlagCommand, NO, @"Ctrl+Cmd+Space");
        expectPressed(@"Danish", kVK_Space, option, NO, @"Option+Space");
        expectPressed(@"US", kVK_Space, 0, NO, nil);
        expectPressed(@"US", kVK_Space, NSEventModifierFlagCommand, NO, nil);
        expectPressed(@"US", kVK_Space, NSEventModifierFlagCommand, YES, @"Cmd+Space");
        expectPressed(@"US", kVK_ANSI_E, NSEventModifierFlagCommand | NSEventModifierFlagShift, YES, @"Shift+Cmd+E");

        expectKey(@"Danish", '.', kVK_ANSI_Period);
        expectKey(@"Danish", ',', kVK_ANSI_Comma);
        expectKey(@"Danish", '-', kVK_ANSI_Slash);
        expectKey(@"Danish", '+', kVK_ANSI_Minus);
        expectKey(@"Danish", 0xC5, kVK_ANSI_LeftBracket);
        expectKey(@"Danish", ':', -1);
        expectKey(@"US", '-', kVK_ANSI_Minus);
        expectKey(@"US", '/', kVK_ANSI_Slash);
        expectKey(@"Dvorak", '.', kVK_ANSI_E);

        NSEventModifierFlags cmd = NSEventModifierFlagCommand;
        expectShortcut(@"Russian", kVK_ANSI_K, cmd, @"k");
        expectShortcut(@"Russian", kVK_ANSI_K, NSEventModifierFlagControl, @"л");
        expectShortcut(@"Russian", kVK_ANSI_Comma, cmd, @",");
        expectShortcut(@"Ukrainian", kVK_ANSI_K, cmd, @"k");
        expectShortcut(@"French", kVK_ANSI_Q, cmd, @"a");
        expectShortcut(@"German", kVK_ANSI_Z, cmd, @"y");
        expectShortcut(@"Dvorak", kVK_ANSI_K, cmd, @"t");
        expectShortcut(@"Dvorak", kVK_ANSI_V, cmd, @"k");
        expectShortcut(@"DVORAK-QWERTYCMD", kVK_ANSI_K, cmd, @"k");

        NSEventModifierFlags shifted = cmd | NSEventModifierFlagShift;
        expectMatch(@"Danish", kVK_ANSI_7, shifted, @"/", YES);
        expectMatch(@"Danish", kVK_ANSI_7, shifted, @"7", YES);
        expectMatch(@"Danish", kVK_ANSI_7, cmd, @"/", NO);
        expectMatch(@"Danish", kVK_ANSI_7, shifted | NSEventModifierFlagOption, @"/", YES);
        expectMatch(@"Danish", kVK_ANSI_Minus, shifted, @"?", YES);
        expectMatch(@"Danish", kVK_ANSI_K, shifted, @"k", YES);
        expectMatch(@"US", kVK_ANSI_Equal, shifted, @"+", YES);
        expectMatch(@"US", kVK_ANSI_Equal, shifted, @"=", YES);
        expectMatch(@"US", kVK_ANSI_Equal, cmd, @"+", NO);
        expectMatch(@"US", kVK_ANSI_Slash, shifted, @"?", YES);
        expectMatch(@"US", kVK_ANSI_Slash, NSEventModifierFlagControl | NSEventModifierFlagShift, @"?", YES);
        expectMatch(@"US", kVK_ANSI_K, shifted, @"k", YES);
        expectMatch(@"French", kVK_ANSI_Q, shifted, @"a", YES);
        expectMatch(@"French", kVK_ANSI_Q, shifted, @"q", NO);
        expectMatch(@"Russian", kVK_ANSI_K, shifted, @"k", YES);
        expectMatch(@"DVORAK-QWERTYCMD", kVK_ANSI_K, shifted, @"k", YES);
        expectMatch(@"DVORAK-QWERTYCMD", kVK_ANSI_K, shifted, @"t", NO);
    }
}
