#import "Launcher.h"
#import "GuidePlacement.h"
#import <ServiceManagement/ServiceManagement.h>

static NSString *const settingsApp = @"com.apple.systempreferences";
// set once macOS has allowed Bloodcast, so a later refusal points at an old entry in the list
static NSString *const allowedBefore = @"AccessibilityAllowed";
static const NSSize guideSize = {372, 80};
static const CGFloat appIconSide = 48;

typedef NS_ENUM(NSInteger, GuideStep) { StepDrag, StepReplace, StepSwitch, StepAdd, StepEveryApp, StepDone };

BOOL accessAllowed(void) {
    BOOL allowed = bc_access() != 0;
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    if (allowed && ![defaults boolForKey:allowedBefore]) [defaults setBool:YES forKey:allowedBefore];
    return allowed;
}

// From macOS 27.3 apps are picked with + instead of dropped into the list.
static BOOL picksApps(void) {
    return [NSProcessInfo.processInfo isOperatingSystemAtLeastVersion:(NSOperatingSystemVersion){27, 3, 0}];
}

static BOOL cannotDrag(void) { return NSWorkspace.sharedWorkspace.voiceOverEnabled || NSApp.fullKeyboardAccessEnabled; }

// macOS 27.3 can allow Bloodcast in single apps only. AXIsProcessTrusted says yes to that and bc_access says no.
static BOOL someApps(void) { return picksApps() && AXIsProcessTrusted(); }

static OSStatus automationStatus(NSString *target) {
    NSAppleEventDescriptor *address = [NSAppleEventDescriptor descriptorWithBundleIdentifier:target];
    return AEDeterminePermissionToAutomateTarget(address.aeDesc, typeWildCard, typeWildCard, false);
}

// The answer comes from another process, so it's asked for off the main thread.
void readAutomation(void (^done)(AutomationAccess access)) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        OSStatus finder = automationStatus(@"com.apple.finder"), events = automationStatus(@"com.apple.systemevents");
        AutomationAccess access = finder == errAEEventNotPermitted || events == errAEEventNotPermitted ? AutomationBlocked :
            finder == noErr || events == noErr ? AutomationAllowed : AutomationUnasked;
        dispatch_async(dispatch_get_main_queue(), ^{ done(access); });
    });
}

@interface AppIcon : NSButton <NSDraggingSource>
@property BOOL draggable, dragging;
@property(copy) void (^dropped)(void);
@end

@interface GuidePanel : NSPanel
@end

@interface PermissionGuide : NSObject
@property GuidePanel *panel;
@property AppIcon *icon;
@property NSTextField *title, *line;
@property NSButton *skip;
@property NSImageView *mark;
@property Permission permission;
@property GuideStep step;
@property NSRunningApplication *settings;
@property NSTimer *timer;
@property NSRect around;
@property CFTimeInterval opened, checked, moved, droppedAt;
@property BOOL seen, fronted, asking, placed;
@end

static PermissionGuide *guide;

static NSURL *appLocation(void) {
    NSBundle *bundle = NSBundle.mainBundle;
    return bundle.bundleIdentifier ? bundle.bundleURL : bundle.executableURL;
}

@implementation AppIcon {
    NSPoint _pressed;
}
- (void)resetCursorRects { if (_draggable) [self addCursorRect:self.bounds cursor:NSCursor.openHandCursor]; }
- (void)mouseDown:(NSEvent *)event { _pressed = event.locationInWindow; }
- (void)mouseDragged:(NSEvent *)event {
    NSPoint now = event.locationInWindow;
    if (!_draggable || _dragging || hypot(now.x - _pressed.x, now.y - _pressed.y) < 3) return;
    NSDraggingItem *item = [[NSDraggingItem alloc] initWithPasteboardWriter:appLocation()];
    [item setDraggingFrame:self.bounds contents:self.image];
    NSDraggingSession *session = [self beginDraggingSessionWithItems:@[item] event:event source:self];
    session.animatesToStartingPositionsOnCancelOrFail = !reduceMotion();
}
- (void)mouseUp:(NSEvent *)event { if (!_dragging) [self performClick:nil]; }
- (NSDragOperation)draggingSession:(NSDraggingSession *)session sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
    return context == NSDraggingContextOutsideApplication ? NSDragOperationCopy : NSDragOperationNone;
}
- (void)draggingSession:(NSDraggingSession *)session willBeginAtPoint:(NSPoint)point {
    _dragging = YES;
    self.alphaValue = 0.3;
    // the guide can lie on top of the list, which has to get the drop
    self.window.ignoresMouseEvents = YES;
}
- (void)draggingSession:(NSDraggingSession *)session endedAtPoint:(NSPoint)point operation:(NSDragOperation)operation {
    _dragging = NO;
    self.alphaValue = 1;
    self.window.ignoresMouseEvents = NO;
    if (operation != NSDragOperationNone && _dropped) _dropped();
}
@end

@implementation GuidePanel
- (BOOL)canBecomeKeyWindow { return YES; }
- (void)cancelOperation:(id)sender { dispatch_async(dispatch_get_main_queue(), ^{ closePermissionGuide(); }); }
@end

@implementation PermissionGuide
- (void)build {
    NSRect bounds = {NSZeroPoint, guideSize};
    _panel = [[GuidePanel alloc] initWithContentRect:bounds styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
        backing:NSBackingStoreBuffered defer:NO];
    keepColors(_panel);
    _panel.title = @"Bloodcast permission";
    _panel.opaque = NO;
    _panel.backgroundColor = NSColor.clearColor;
    _panel.hasShadow = YES;
    _panel.level = NSFloatingWindowLevel;
    _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    _panel.hidesOnDeactivate = NO;
    _panel.releasedWhenClosed = NO;
    _panel.animationBehavior = NSWindowAnimationBehaviorNone;
    BOOL plain = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency;
    NSBox *body = [[NSBox alloc] initWithFrame:bounds];
    body.boxType = NSBoxCustom;
    body.borderWidth = 0;
    body.cornerRadius = panelRadius;
    body.contentViewMargins = NSZeroSize;
    body.wantsLayer = YES;
    // the welcome window's frost, which keeps small text readable over any wallpaper
    body.fillColor = plain ? NSColor.windowBackgroundColor : [NSColor colorWithName:nil dynamicProvider:^NSColor *(NSAppearance *look) {
        BOOL dark = [[look bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]] isEqual:NSAppearanceNameDarkAqua];
        return [NSColor colorWithWhite:dark ? 0.065 : 1 alpha:0.42];
    }];
    _panel.contentView = body;
    if (@available(macOS 26, *)) {
        if (!plain) {
            NSGlassEffectView *glass = [[NSGlassEffectView alloc] initWithFrame:bounds];
            glass.style = NSGlassEffectViewStyleRegular;
            glass.cornerRadius = panelRadius;
            glass.contentView = body;
            _panel.contentView = glass;
        }
    }
    _icon = [AppIcon buttonWithImage:[NSWorkspace.sharedWorkspace iconForFile:appLocation().path] target:self action:@selector(pressIcon:)];
    _icon.frame = NSMakeRect(16, (guideSize.height - appIconSide) / 2, appIconSide, appIconSide);
    _icon.image.size = _icon.frame.size;
    _icon.title = @"";
    _icon.imagePosition = NSImageOnly;
    _icon.bordered = NO;
    _icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    _icon.wantsLayer = YES;
    __weak PermissionGuide *weak = self;
    _icon.dropped = ^{ weak.droppedAt = CACurrentMediaTime(); };
    [body addSubview:_icon];
    _skip = [HoverButton buttonWithTitle:@"Skip" target:self action:@selector(skip:)];
    _skip.bordered = NO;
    _skip.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
    _skip.contentTintColor = ink(0.68);
    _skip.layer.cornerRadius = 14;
    _skip.frame = NSMakeRect(guideSize.width - 12 - 52, (guideSize.height - 28) / 2, 52, 28);
    [body addSubview:_skip];
    NSImage *check = [NSImage imageWithSystemSymbolName:@"checkmark.circle.fill" accessibilityDescription:nil];
    _mark = [NSImageView imageViewWithImage:[check imageWithSymbolConfiguration:
        [NSImageSymbolConfiguration configurationWithPointSize:20 weight:NSFontWeightMedium]]];
    _mark.contentTintColor = NSColor.systemGreenColor;
    _mark.frame = NSMakeRect(guideSize.width - 20 - 24, (guideSize.height - 24) / 2, 24, 24);
    _mark.wantsLayer = YES;
    [body addSubview:_mark];
    CGFloat left = NSMaxX(_icon.frame) + 12, width = NSMinX(_skip.frame) - left - 4;
    _title = label(@"", NSMakeRect(left, guideSize.height / 2 + 1, width, 17), 13, NSFontWeightMedium, NSColor.labelColor);
    _line = label(@"", NSMakeRect(left, guideSize.height / 2 - 18, width, 16), 12, NSFontWeightRegular, ink(0.62));
    [body addSubview:_title];
    [body addSubview:_line];
}
- (void)show:(GuideStep)step {
    _step = step;
    NSString *title, *line;
    switch (step) {
        case StepDrag:
            title = @"Drag Bloodcast into the list";
            line = @"Already there? Remove it with − first.";
            break;
        case StepReplace:
            title = @"Remove Bloodcast from the list";
            line = picksApps() ? @"Click −, then add it again with +." : cannotDrag() ? @"Click −, then press the icon here." :
                @"Click −, then drag it back in from here.";
            break;
        case StepSwitch:
            title = _permission == PermissionAutomation ? @"Turn on Finder and System Events" : @"Turn on Bloodcast in the list";
            line = _permission == PermissionAutomation ? @"They’re under Bloodcast in the list." :
                _permission == PermissionLogin ? @"Then it opens when you log in." : @"Already on? Remove it with − first.";
            break;
        case StepAdd:
            title = @"Click + and choose Bloodcast";
            line = @"Then Override System Protections.";
            break;
        case StepEveryApp:
            title = @"Allow Bloodcast in every app";
            line = @"Remove it with −, then add it again.";
            break;
        case StepDone:
            title = @"All set";
            line = _permission == PermissionAutomation ? @"Bloodcast can run system commands." :
                _permission == PermissionLogin ? @"Bloodcast opens when you log in." : @"Bloodcast can paste into your apps.";
            break;
    }
    _title.stringValue = title;
    _line.stringValue = line;
    _skip.hidden = step == StepDone;
    _mark.hidden = step != StepDone;
    _icon.draggable = _permission == PermissionAccess && !picksApps() && step != StepDone;
    _icon.enabled = _icon.draggable;
    [_icon.cell setImageDimsWhenDisabled:NO];
    // VoiceOver reads the cell
    _icon.cell.accessibilityLabel = _icon.draggable ? @"Add Bloodcast to the list" : @"Bloodcast";
    _icon.toolTip = _icon.draggable ? @"Drag into the list, or click to let macOS add it" : nil;
    [_panel invalidateCursorRectsForView:_icon];
    if (step == StepDone) arrive(_mark, 0, -4, 0.2);
    if (_placed) [self announce];
}
- (void)announce {
    NSAccessibilityPostNotificationWithUserInfo(NSApp, NSAccessibilityAnnouncementRequestedNotification, @{
        NSAccessibilityAnnouncementKey:[NSString stringWithFormat:@"%@. %@", _title.stringValue, _line.stringValue],
        NSAccessibilityPriorityKey:@(NSAccessibilityPriorityHigh)
    });
}
- (void)skip:(id)sender { dispatch_async(dispatch_get_main_queue(), ^{ closePermissionGuide(); }); }
- (void)pressIcon:(id)sender { [self askSystem]; }
// macOS lists Bloodcast itself, switched off, for anyone who can't drag. From 27.3 it only puts it under +.
- (void)askSystem {
    AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)@{(__bridge id)kAXTrustedCheckOptionPrompt: @YES});
    if (!picksApps()) [self show:StepSwitch];
}
- (void)open {
    _opened = CACurrentMediaTime();
    [self build];
    if (_permission == PermissionLogin) {
        [self show:StepSwitch];
        [SMAppService openSystemSettingsLoginItems];
    } else {
        if (_permission == PermissionAutomation) {
            [self show:StepSwitch];
            // its switch can only be read while it runs
            NSWorkspaceOpenConfiguration *quiet = [NSWorkspaceOpenConfiguration configuration];
            quiet.activates = NO;
            NSURL *events = [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:@"com.apple.systemevents"];
            if (events) [NSWorkspace.sharedWorkspace openApplicationAtURL:events configuration:quiet completionHandler:nil];
        } else {
            BOOL before = [NSUserDefaults.standardUserDefaults boolForKey:allowedBefore];
            [self show:someApps() ? StepEveryApp : before ? StepReplace : picksApps() ? StepAdd : StepDrag];
            if (picksApps() || (!before && cannotDrag())) [self askSystem];
        }
        NSString *page = _permission == PermissionAutomation ? @"Privacy_Automation" : @"Privacy_Accessibility";
        [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:
            [@"x-apple.systempreferences:com.apple.preference.security?" stringByAppendingString:page]]];
    }
    [self tick];
}
- (void)close {
    [_timer invalidate];
    _timer = nil;
    [_panel orderOut:nil];
    _panel.contentView = nil;
}
// Window positions need no permission, only their titles do.
- (NSRect)settingsWindow {
    if (!_settings || _settings.terminated)
        _settings = [NSRunningApplication runningApplicationsWithBundleIdentifier:settingsApp].firstObject;
    if (!_settings) return NSZeroRect;
    NSArray *list = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
    CGRect best = CGRectZero;
    for (NSDictionary *entry in list) {
        if ([entry[(__bridge id)kCGWindowOwnerPID] intValue] != _settings.processIdentifier || [entry[(__bridge id)kCGWindowLayer] intValue]) continue;
        CGRect bounds;
        if (CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)entry[(__bridge id)kCGWindowBounds], &bounds) &&
            bounds.size.width * bounds.size.height > best.size.width * best.size.height) best = bounds;
    }
    if (best.size.width < 300 || best.size.height < 200) return NSZeroRect;
    best.origin.y = NSMaxY(NSScreen.screens.firstObject.frame) - CGRectGetMaxY(best);
    return best;
}
- (void)place:(NSRect)window {
    NSScreen *home = pointerScreen();
    CGFloat most = 0;
    for (NSScreen *screen in NSScreen.screens) {
        NSRect shared = NSIntersectionRect(window, screen.frame);
        if (NSWidth(shared) * NSHeight(shared) > most) { most = NSWidth(shared) * NSHeight(shared); home = screen; }
    }
    NSRect area = home.visibleFrame;
    NSPoint origin = NSIsEmptyRect(window) ? NSMakePoint(round(NSMidX(area) - guideSize.width / 2), NSMinY(area) + 48) :
        guideOrigin(window, area, guideSize);
    if (!NSEqualPoints(origin, _panel.frame.origin)) [_panel setFrameOrigin:origin];
    if (_panel.visible) return;
    [_panel orderFrontRegardless];
    if (_placed) return;
    _placed = YES;
    arrive(_panel.contentView, 0, 8, 0.22);
    [self announce];
    if (_icon.draggable) [self hint];
}
// One small lift shows that the icon can be picked up.
- (void)hint {
    if (reduceMotion()) return;
    CAKeyframeAnimation *lift = [CAKeyframeAnimation animationWithKeyPath:@"transform.translation.y"];
    lift.values = @[@0, @6, @0];
    lift.timingFunctions = @[[CAMediaTimingFunction functionWithControlPoints:0.2 :0.75 :0.2 :1], [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut]];
    lift.beginTime = CACurrentMediaTime() + 0.5;
    lift.duration = 0.55;
    [_icon.layer addAnimation:lift forKey:@"lift"];
}
- (void)follow {
    if (_icon.dragging) return;
    CFTimeInterval now = CACurrentMediaTime();
    NSRect window = [self settingsWindow];
    if (NSIsEmptyRect(window)) {
        // closing System Settings ends the guide, and a window on another space only hides it
        if (_seen && !_settings) { closePermissionGuide(); return; }
        if (_seen) [_panel orderOut:nil];
        else if (now - _opened > 5) [self place:NSZeroRect];
        return;
    }
    _seen = YES;
    if (!NSEqualRects(window, _around)) { _around = window; _moved = now; }
    NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
    if ([front isEqual:_settings]) _fronted = YES;
    BOOL elsewhere = _fronted && front.activationPolicy == NSApplicationActivationPolicyRegular && ![front isEqual:_settings];
    if (elsewhere) [_panel orderOut:nil];
    else [self place:window];
}
- (void)check {
    CFTimeInterval now = CACurrentMediaTime();
    if (_step == StepDone || _asking || now - _checked < 0.5) return;
    _checked = now;
    if (_permission == PermissionAutomation) {
        _asking = YES;
        __weak PermissionGuide *weak = self;
        readAutomation(^(AutomationAccess access) {
            weak.asking = NO;
            if (access == AutomationAllowed) [weak finish];
        });
        return;
    }
    if (_permission == PermissionLogin ? SMAppService.mainAppService.status == SMAppServiceStatusEnabled : accessAllowed()) {
        [self finish];
        return;
    }
    // macOS took the app but still refuses, so an old entry is in the way. Leave time for the password.
    if (_step == StepDrag && _droppedAt && now - _droppedAt > 8) [self show:StepReplace];
    if (_step == StepAdd && someApps()) [self show:StepEveryApp];
}
- (void)finish {
    if (_step == StepDone) return;
    [self show:StepDone];
    permissionsChanged();
    __weak PermissionGuide *weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.6 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        if (!weak || weak != guide) return;
        closePermissionGuide();
        if (app.welcome.visible) bringForward(app.welcome);
    });
}
- (void)tick {
    [self follow];
    if (guide != self) return;
    [self check];
    __weak PermissionGuide *weak = self;
    _timer = [NSTimer timerWithTimeInterval:CACurrentMediaTime() - _moved < 0.5 ? 1.0 / 60 : 0.1 repeats:NO block:^(NSTimer *timer) { [weak tick]; }];
    [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
}
@end

void openPermissionGuide(Permission permission) {
    closePermissionGuide();
    if (permission == PermissionAccess && accessAllowed()) return;
    guide = [PermissionGuide new];
    guide.permission = permission;
    [guide open];
}

void closePermissionGuide(void) {
    PermissionGuide *old = guide;
    guide = nil;
    [old close];
}

void permissionsChanged(void) {
    settingsPermissionsChanged();
    welcomePermissionsChanged();
}

void watchPermissions(void) {
    accessAllowed();
    // macOS posts this when the list changes, a moment before the answer does
    [NSDistributedNotificationCenter.defaultCenter addObserverForName:@"com.apple.accessibility.api" object:nil queue:NSOperationQueue.mainQueue
        usingBlock:^(NSNotification *note) {
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.3 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ if (app) permissionsChanged(); });
        }];
}

void bc_ask_access(void) {
    @autoreleasepool { openPermissionGuide(PermissionAccess); }
}

void bc_ask_automation(void) {
    @autoreleasepool { openPermissionGuide(PermissionAutomation); }
}
