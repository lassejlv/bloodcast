#import "Launcher.h"

typedef NS_ENUM(uint32_t, ToastTone) { ToastInfo, ToastSuccess, ToastFailure, ToastWorking };

static const CGFloat toastGap = 12, toastTextWidth = 420;
static NSPanel *toast;
static NSUInteger serial;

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
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
        context.duration = reduceMotion() ? 0 : 0.12;
        old.animator.alphaValue = 0;
    } completionHandler:^{ [old orderOut:nil]; }];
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

void bc_toast(uint32_t tone, const uint8_t *text, size_t len) {
    @autoreleasepool {
        BOOL replacing = toast != nil;
        if (!len) {
            if (replacing) dismissToast();
            return;
        }
        NSString *message = [str(text, len) stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
        CGFloat left = tone == ToastInfo ? 16 : 36;
        NSTextField *line = label(message, NSZeroRect, 13, NSFontWeightMedium, NSColor.labelColor);
        CGFloat width = ceil(line.fittingSize.width);
        BOOL wraps = width > toastTextWidth;
        if (wraps) {
            width = toastTextWidth;
            line.lineBreakMode = NSLineBreakByWordWrapping;
            line.maximumNumberOfLines = 2;
            line.cell.truncatesLastVisibleLine = YES;
        }
        CGFloat height = wraps ? 52 : pillHeight;
        line.frame = NSMakeRect(left, wraps ? 9 : 10, width, wraps ? 34 : 16);
        NSRect bounds = NSMakeRect(0, 0, left + width + 16, height);

        NSPanel *panel = [[NSPanel alloc] initWithContentRect:bounds styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
        keepColors(panel);
        panel.appearance = app.window.appearance;
        panel.backgroundColor = NSColor.clearColor;
        panel.opaque = NO;
        panel.hasShadow = YES;
        panel.level = NSStatusWindowLevel;
        panel.collectionBehavior = app.window.collectionBehavior;
        panel.hidesOnDeactivate = NO;
        panel.ignoresMouseEvents = YES;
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
        NSView *root = [[NSView alloc] initWithFrame:bounds];
        [root addSubview:pill];
        panel.contentView = root;

        [toast orderOut:nil];
        toast = panel;
        placeToast();
        [panel orderFrontRegardless];
        if (!replacing) arrive(pill, 0, app.shown ? 8 : -8, 0.19);
        NSAccessibilityPostNotificationWithUserInfo(NSApp, NSAccessibilityAnnouncementRequestedNotification, @{
            NSAccessibilityAnnouncementKey:message,
            NSAccessibilityPriorityKey:@(tone == ToastFailure ? NSAccessibilityPriorityHigh : NSAccessibilityPriorityMedium)
        });

        NSUInteger current = ++serial;
        if (tone == ToastWorking) return;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (tone == ToastFailure ? 5 : 2.5) * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            if (current == serial) dismissToast();
        });
    }
}
