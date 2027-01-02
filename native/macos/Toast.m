#import "Launcher.h"

typedef NS_ENUM(uint32_t, ToastTone) { ToastInfo, ToastSuccess, ToastFailure, ToastWorking };

static const CGFloat toastGap = 12, toastTextWidth = 420;
static const CGFloat toastButton = 24, toastButtonWidth = 140;
static NSPanel *toast;
static NSUInteger serial;
// The number of a toast with buttons, which the app hears back with a click or the end of it.
static uint32_t offered;
static BOOL offering;

static void report(uint32_t what) { emit(61 | (offered << 2 | what) << 8); }

void placeToast(void) {
    if (!toast) return;
    NSSize size = toast.frame.size;
    NSRect area = (app.shown ? app.window.screen : pointerScreen()).visibleFrame;
    CGFloat x = NSMidX(area), y = NSMinY(area) + 48;
    if (app.shown) {
        x = NSMidX(app.window.frame);
        y = MAX(NSMinY(area) + toastGap, NSMinY(app.window.frame) - toastGap - size.height);
    }
    [toast setFrameOrigin:NSMakePoint(round(x - size.width / 2), round(y))];
}

static void dismissToast(void) {
    NSPanel *old = toast;
    toast = nil;
    serial++;
    offering = NO;
    old.ignoresMouseEvents = YES;
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
        context.duration = reduceMotion() ? 0 : 0.12;
        old.animator.alphaValue = 0;
    } completionHandler:^{ [old orderOut:nil]; }];
}

static void expireToast(CFTimeInterval seconds) {
    NSUInteger current = ++serial;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        if (current != serial) return;
        if (offering) report(3);
        dismissToast();
    });
}

// Waits while the pointer is on it, so a button never leaves from under it.
@interface ToastBody : NSView
@property CFTimeInterval seconds;
@end
@implementation ToastBody
- (void)mouseEntered:(NSEvent *)event { if (_seconds) serial++; }
- (void)mouseExited:(NSEvent *)event { if (_seconds && offering) expireToast(2.5); }
@end

@interface ToastButton : HoverButton
@end
@implementation ToastButton
// The toast never becomes the key window, and the first click counts all the same.
- (BOOL)acceptsFirstMouse:(NSEvent *)event { return YES; }
- (void)choose:(id)sender {
    if (!offering) return;
    offering = NO;
    report((uint32_t)self.tag);
}
@end

static ToastButton *toastChoice(NSString *title, NSInteger index) {
    NSDictionary *look = @{NSFontAttributeName:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium], NSForegroundColorAttributeName:NSColor.labelColor};
    NSString *shown = title;
    for (NSUInteger left = title.length; left && [shown sizeWithAttributes:look].width > toastButtonWidth - 20; ) {
        left = [title rangeOfComposedCharacterSequenceAtIndex:left - 1].location;
        shown = [[title substringToIndex:left] stringByAppendingString:@"…"];
    }
    ToastButton *button = [[ToastButton alloc] initWithFrame:NSZeroRect];
    button.bordered = NO;
    button.tag = index;
    button.target = button;
    button.action = @selector(choose:);
    button.attributedTitle = [[NSAttributedString alloc] initWithString:shown attributes:look];
    button.accessibilityLabel = title;
    [button setFrameSize:NSMakeSize(ceil(button.attributedTitle.size.width) + 20, toastButton)];
    button.layer.cornerRadius = toastButton / 2;
    button.restingShade = 0.08;
    return button;
}

static NSView *toastMark(ToastTone tone) {
    if (tone == ToastWorking) {
        NSProgressIndicator *spinner = [NSProgressIndicator new];
        spinner.style = NSProgressIndicatorStyleSpinning;
        spinner.controlSize = NSControlSizeSmall;
        [spinner startAnimation:nil];
        return spinner;
    }
    BOOL failed = tone == ToastFailure;
    NSImage *symbol = [NSImage imageWithSystemSymbolName:failed ? @"xmark.circle.fill" : @"checkmark.circle.fill" accessibilityDescription:nil];
    NSImageView *mark = [NSImageView imageViewWithImage:[symbol imageWithSymbolConfiguration:
        [NSImageSymbolConfiguration configurationWithPointSize:14 weight:NSFontWeightMedium]]];
    mark.contentTintColor = failed ? NSColor.systemRedColor : NSColor.systemGreenColor;
    return mark;
}

void bc_toast(uint32_t tone, const uint8_t *text, size_t len, const uint8_t *choices, size_t clen, uint32_t number) {
    @autoreleasepool {
        BOOL replacing = toast != nil;
        if (!len) {
            if (replacing) dismissToast();
            return;
        }
        NSString *message = [str(text, len) stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
        CGFloat left = tone == ToastInfo ? 16 : 36;
        NSMutableArray<ToastButton *> *buttons = [NSMutableArray new];
        // Long buttons take their room from the text, so the toast is never wider than the launcher.
        CGFloat most = panelWidth - left - 14;
        if (clen) for (NSString *title in [str(choices, clen) componentsSeparatedByString:@"\n"]) {
            ToastButton *button = toastChoice(title, (NSInteger)buttons.count);
            [buttons addObject:button];
            most -= NSWidth(button.frame) + 6;
        }
        NSTextField *line = label(message, NSZeroRect, 13, NSFontWeightMedium, NSColor.labelColor);
        CGFloat width = ceil(line.fittingSize.width), limit = MIN(toastTextWidth, most);
        BOOL wraps = width > limit;
        if (wraps) {
            width = limit;
            line.lineBreakMode = NSLineBreakByWordWrapping;
            line.maximumNumberOfLines = 2;
            line.cell.truncatesLastVisibleLine = YES;
        }
        CGFloat height = wraps ? 52 : pillHeight;
        line.frame = NSMakeRect(left, wraps ? 9 : 10, width, wraps ? 34 : 16);
        CGFloat right = left + width + (buttons.count ? 14 : 16);
        for (ToastButton *button in buttons) {
            [button setFrameOrigin:NSMakePoint(right, (height - toastButton) / 2)];
            right = NSMaxX(button.frame) + 6;
        }
        NSRect bounds = NSMakeRect(0, 0, right, height);

        NSPanel *panel = [[NSPanel alloc] initWithContentRect:bounds styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
        keepColors(panel);
        panel.appearance = app.window.appearance;
        panel.backgroundColor = NSColor.clearColor;
        panel.opaque = NO;
        panel.hasShadow = YES;
        panel.level = NSStatusWindowLevel;
        panel.collectionBehavior = app.window.collectionBehavior;
        panel.hidesOnDeactivate = NO;
        panel.ignoresMouseEvents = !buttons.count;
        panel.releasedWhenClosed = NO;
        panel.animationBehavior = NSWindowAnimationBehaviorNone;
        FooterPill *pill = [[FooterPill alloc] initWithFrame:bounds];
        [pill useGlass:app.glass];
        if (app.body.layer.backgroundColor) {
            pill.content.wantsLayer = YES;
            pill.content.layer.cornerRadius = pillHeight / 2;
            pill.content.layer.backgroundColor = app.body.layer.backgroundColor;
        }
        if (tone != ToastInfo) {
            NSView *mark = toastMark(tone);
            mark.frame = NSMakeRect(13, (height - 16) / 2, 16, 16);
            [pill.content addSubview:mark];
        }
        [pill.content addSubview:line];
        for (ToastButton *button in buttons) [pill.content addSubview:button];
        CFTimeInterval seconds = tone == ToastWorking ? 0 : buttons.count || tone == ToastFailure ? 5 : 2.5;
        ToastBody *root = [[ToastBody alloc] initWithFrame:bounds];
        root.seconds = seconds;
        [root addSubview:pill];
        if (buttons.count) [root addTrackingArea:[[NSTrackingArea alloc] initWithRect:bounds
            options:NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways owner:root userInfo:nil]];
        panel.contentView = root;
        // The color depends on the appearance, which comes with the window.
        for (ToastButton *button in buttons) shade(button, button.layer, button.restingShade);

        [toast orderOut:nil];
        toast = panel;
        offering = buttons.count > 0;
        offered = number;
        placeToast();
        [panel orderFrontRegardless];
        if (!replacing) arrive(pill, 0, app.shown ? 8 : -8, 0.19);
        NSAccessibilityPostNotificationWithUserInfo(NSApp, NSAccessibilityAnnouncementRequestedNotification, @{
            NSAccessibilityAnnouncementKey:message,
            NSAccessibilityPriorityKey:@(tone == ToastFailure ? NSAccessibilityPriorityHigh : NSAccessibilityPriorityMedium)
        });

        serial++;
        if (seconds) expireToast(seconds);
    }
}
