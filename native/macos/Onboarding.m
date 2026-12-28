#import "Launcher.h"

static const CGFloat guideWidth = 680, guideHeight = 520, stageTop = 34, stageHeight = 292;
enum { stepWelcome, stepShortcut, stepLook, stepAccess, stepExtensions, stepReady, stepCount };

static NSColor *inverse(NSView *view) {
    NSString *name = [view.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]];
    return [name isEqual:NSAppearanceNameDarkAqua] ? [NSColor colorWithWhite:0.08 alpha:1] : NSColor.whiteColor;
}

@interface Keycap : NSView
@property(nonatomic) BOOL pressed;
@property NSString *symbol, *name;
@end

@implementation Keycap
- (BOOL)isFlipped { return YES; }
- (void)setPressed:(BOOL)pressed {
    if (_pressed == pressed) return;
    _pressed = pressed;
    self.needsDisplay = YES;
    if (reduceMotion()) return;
    CASpringAnimation *push = [CASpringAnimation animationWithKeyPath:@"transform.translation.y"];
    push.fromValue = @(pressed ? 0 : -3);
    push.toValue = @(pressed ? -3 : 0);
    push.stiffness = 700;
    push.damping = 26;
    push.duration = push.settlingDuration;
    push.fillMode = kCAFillModeForwards;
    push.removedOnCompletion = !pressed;
    [self.layer addAnimation:push forKey:@"push"];
}
- (void)drawRect:(NSRect)dirty {
    NSRect cap = NSInsetRect(self.bounds, 1, 1);
    NSBezierPath *shape = [NSBezierPath bezierPathWithRoundedRect:cap xRadius:18 yRadius:18];
    [[NSColor.labelColor colorWithAlphaComponent:_pressed ? 0.92 : 0.08] setFill];
    [shape fill];
    NSColor *text = _pressed ? inverse(self) : NSColor.labelColor;
    NSDictionary *big = @{NSFontAttributeName:[NSFont systemFontOfSize:30 weight:NSFontWeightRegular], NSForegroundColorAttributeName:text};
    NSDictionary *small = @{NSFontAttributeName:[NSFont systemFontOfSize:13 weight:NSFontWeightMedium], NSForegroundColorAttributeName:text};
    NSSize size = [_name sizeWithAttributes:small];
    if (_symbol) [_symbol drawAtPoint:NSMakePoint(NSMaxX(cap) - [_symbol sizeWithAttributes:big].width - 14, 8) withAttributes:big];
    [_name drawAtPoint:NSMakePoint(_symbol ? 16 : NSMidX(cap) - size.width / 2, _symbol ? NSMaxY(cap) - size.height - 12 : NSMidY(cap) - size.height / 2) withAttributes:small];
}
@end

@implementation LookChoice {
    CALayer *_picture;
}
- (BOOL)isFlipped { return YES; }
- (void)setChosen:(BOOL)chosen {
    _chosen = chosen;
    self.needsDisplay = YES;
    self.accessibilityValue = @(chosen);
}
// Drawn into a bitmap of its own, because on a Retina display Core Animation draws anything this
// large on the GPU, which costs about 50 MB for a second.
- (void)drawRect:(NSRect)dirty {
    if (!_picture) {
        _picture = [CALayer layer];
        [self.layer addSublayer:_picture];
    }
    CGFloat scale = self.window.backingScaleFactor ?: 2;
    CGContextRef context = CGBitmapContextCreate(NULL, ceil(NSWidth(self.bounds) * scale), ceil(NSHeight(self.bounds) * scale), 8, 0,
        NSColorSpace.sRGBColorSpace.CGColorSpace, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    if (!context) return;
    CGContextTranslateCTM(context, 0, CGBitmapContextGetHeight(context));
    CGContextScaleCTM(context, scale, -scale);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:context flipped:YES];
    [self drawPicture];
    [NSGraphicsContext restoreGraphicsState];
    [CATransaction begin];
    CATransaction.disableActions = YES;
    _picture.frame = self.bounds;
    _picture.contentsScale = scale;
    _picture.contents = CFBridgingRelease(CGBitmapContextCreateImage(context));
    [CATransaction commit];
    CGContextRelease(context);
}
- (void)drawPicture {
    NSRect card = NSMakeRect(5, 5, NSWidth(self.bounds) - 10, NSHeight(self.bounds) - 36);
    NSColor *paint = _light ? NSColor.blackColor : NSColor.whiteColor;
    NSBezierPath *shape = [NSBezierPath bezierPathWithRoundedRect:card xRadius:16 yRadius:16];
    [[NSColor colorWithWhite:_light ? 0.97 : 0.12 alpha:0.96] setFill];
    [shape fill];
    CGFloat x = NSMinX(card) + 16, y = NSMinY(card) + 14, w = NSWidth(card) - 32;
    NSString *prompt = w < 190 ? @"Search apps and commands…" : @"Search for apps and commands…";
    [prompt drawAtPoint:NSMakePoint(x, y) withAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:12], NSForegroundColorAttributeName:[paint colorWithAlphaComponent:0.5]}];
    NSArray *rows = @[@[@"clipboard", @"Clipboard History", @0x9562df], @[@"calculator", @"Calculator", @0xf19a39], @[@"emoji-smile", @"Search Emoji", @0xf0a92e]];
    for (NSUInteger i = 0; i < rows.count; i++) {
        CGFloat top = y + 28 + i * 30;
        if (!i) {
            [[paint colorWithAlphaComponent:0.09] setFill];
            [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x - 8, top, w + 16, 28) xRadius:7 yRadius:7] fill];
        }
        NSString *path = [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:[NSString stringWithFormat:@"icons/%@.png", rows[i][0]]];
        [icon(path, [rows[i][2] unsignedIntValue]) drawInRect:NSMakeRect(x, top + 5, 18, 18) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
        [rows[i][1] drawAtPoint:NSMakePoint(x + 27, top + 6) withAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium], NSForegroundColorAttributeName:paint}];
    }
    if (_chosen) {
        [NSColor.labelColor setStroke];
        NSBezierPath *ring = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(card, -3.5, -3.5) xRadius:19 yRadius:19];
        ring.lineWidth = 2;
        [ring stroke];
    }
    NSString *name = _light ? @"Light" : @"Dark";
    NSDictionary *style = @{NSFontAttributeName:[NSFont systemFontOfSize:13 weight:NSFontWeightMedium], NSForegroundColorAttributeName:_chosen ? NSColor.labelColor : ink(0.55)};
    [name drawAtPoint:NSMakePoint(NSMidX(card) - [name sizeWithAttributes:style].width / 2, NSMaxY(card) + 10) withAttributes:style];
}
@end

@interface MainButton : NSButton
@end

@implementation MainButton
- (NSSize)intrinsicContentSize {
    return NSMakeSize(ceil([self.title sizeWithAttributes:@{NSFontAttributeName:self.font}].width) + 36, 36);
}
- (void)drawRect:(NSRect)dirty {
    [[NSColor.labelColor colorWithAlphaComponent:self.highlighted ? 0.75 : 0.92] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:18 yRadius:18] fill];
    NSDictionary *style = @{NSFontAttributeName:self.font, NSForegroundColorAttributeName:inverse(self)};
    NSSize size = [self.title sizeWithAttributes:style];
    [self.title drawAtPoint:NSMakePoint(NSMidX(self.bounds) - size.width / 2, NSMidY(self.bounds) - size.height / 2) withAttributes:style];
}
@end

@interface Guide : NSObject
@property Preferences *window;
@property NSView *body, *page, *stage;
@property NSButton *back, *skip;
@property MainButton *next;
@property NSMutableArray<NSView *> *dots;
@property NSArray<Keycap *> *caps;
@property NSArray<LookChoice *> *looks;
@property NSSwitch *history;
@property NSTextField *title, *line, *typed;
@property NSView *result;
@property NSTimer *typing;
@property id keys;
@property NSInteger step, demo;
@property uint32_t flags;
@property BOOL light, keepHistory, extensions, tried, glass, allowed;
@end

static Guide *guide;

static HoverButton *quiet(NSString *title, id target, SEL action) {
    HoverButton *button = [HoverButton buttonWithTitle:title target:target action:action];
    button.bordered = NO;
    button.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
    button.contentTintColor = ink(0.68);
    button.focusRingType = NSFocusRingTypeNone;
    button.layer.cornerRadius = 18;
    CGFloat width = ceil([title sizeWithAttributes:@{NSFontAttributeName:button.font}].width) + 32;
    button.frame = NSMakeRect(0, 0, width, 36);
    return button;
}

static NSTextField *centered(NSString *text, CGFloat y, CGFloat size, NSFontWeight weight, NSColor *color) {
    NSTextField *field = label(text, NSMakeRect(60, y, guideWidth - 120, ceil(size * 1.5)), size, weight, color);
    field.alignment = NSTextAlignmentCenter;
    return field;
}

static NSView *plate(NSRect frame) {
    NSBox *box = [[NSBox alloc] initWithFrame:frame];
    box.boxType = NSBoxCustom;
    box.borderWidth = 0;
    box.cornerRadius = 16;
    box.fillColor = ink(0.06);
    box.contentViewMargins = NSZeroSize;
    return box;
}

static NSString *resource(NSString *name) { return [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:name]; }

@implementation Guide
- (void)open {
    _window = [[Preferences alloc] initWithContentRect:NSMakeRect(0, 0, guideWidth, guideHeight)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskFullSizeContentView
        backing:NSBackingStoreBuffered defer:NO];
    _window.title = @"Welcome to Bloodcast";
    _window.titleVisibility = NSWindowTitleHidden;
    _window.titlebarAppearsTransparent = YES;
    _window.movableByWindowBackground = YES;
    _window.releasedWhenClosed = NO;
    _window.delegate = app;
    _window.opaque = NO;
    _window.backgroundColor = NSColor.clearColor;
    [_window standardWindowButton:NSWindowMiniaturizeButton].hidden = YES;
    [_window standardWindowButton:NSWindowZoomButton].hidden = YES;
    NSRect bounds = NSMakeRect(0, 0, guideWidth, guideHeight);
    _body = [[NSView alloc] initWithFrame:bounds];
    _body.wantsLayer = YES;
    _window.contentView = [self backdrop:bounds];
    app.welcome = _window;
    app.accepted = NO;

    _back = quiet(@"Back", self, @selector(goBack:));
    [_body addSubview:_back];
    _skip = quiet(@"Not Now", self, @selector(decline:));
    [_body addSubview:_skip];
    _next = [MainButton buttonWithTitle:@"" target:self action:@selector(goNext:)];
    _next.bordered = NO;
    _next.focusRingType = NSFocusRingTypeNone;
    _next.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
    _next.keyEquivalent = @"\r";
    [_body addSubview:_next];
    _dots = [NSMutableArray new];
    for (NSInteger i = 0; i < stepCount; i++) {
        NSView *dot = [NSView new];
        dot.wantsLayer = YES;
        dot.layer.cornerRadius = 3;
        [_body addSubview:dot];
        [_dots addObject:dot];
    }
    __weak Guide *weak = self;
    _keys = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskFlagsChanged | NSEventMaskKeyDown | NSEventMaskKeyUp handler:^NSEvent *(NSEvent *event) {
        return [weak heard:event] ? nil : event;
    }];
    [self show:stepWelcome from:0];
    [_window center];
    bringForward(_window);
    arrive(_body, 0, -8, 0.28);
}
- (NSView *)backdrop:(NSRect)bounds {
    if (!NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency) {
        if (@available(macOS 26, *)) {
            NSGlassEffectView *glass = [[NSGlassEffectView alloc] initWithFrame:bounds];
            glass.style = NSGlassEffectViewStyleRegular;
            glass.cornerRadius = panelRadius;
            glass.contentView = _body;
            _body.layer.cornerRadius = panelRadius;
            _body.layer.cornerCurve = kCACornerCurveContinuous;
            _glass = YES;
            return glass;
        }
    }
    NSBox *solid = [[NSBox alloc] initWithFrame:bounds];
    solid.boxType = NSBoxCustom;
    solid.borderWidth = 0;
    solid.cornerRadius = panelRadius;
    solid.contentViewMargins = NSZeroSize;
    solid.fillColor = NSColor.windowBackgroundColor;
    solid.contentView = _body;
    return solid;
}
- (void)close {
    [_typing invalidate];
    _typing = nil;
    if (_keys) [NSEvent removeMonitor:_keys];
    _keys = nil;
}
- (void)show:(NSInteger)step from:(NSInteger)direction {
    [_typing invalidate];
    _typing = nil;
    _step = step;
    _caps = nil;
    _looks = nil;
    _history = nil;
    _window.appearance = [NSAppearance appearanceNamed:_light ? NSAppearanceNameAqua : NSAppearanceNameDarkAqua];
    if (_glass) _body.layer.backgroundColor = [NSColor colorWithWhite:_light ? 1 : 0.065 alpha:0.42].CGColor;
    [_page removeFromSuperview];
    _page = [[NSView alloc] initWithFrame:NSMakeRect(0, 76, guideWidth, guideHeight - 76)];
    _page.wantsLayer = YES;
    _stage = [[NSView alloc] initWithFrame:NSMakeRect(0, NSHeight(_page.bounds) - stageTop - stageHeight, guideWidth, stageHeight)];
    [_page addSubview:_stage];
    NSString *title, *line, *next = @"Continue";
    switch (step) {
        case stepWelcome:
            title = @"Welcome to Bloodcast";
            line = @"Apps, files, answers and commands. Just type what you want.";
            next = @"Get Started";
            [self buildDemo];
            break;
        case stepShortcut:
            [self buildShortcut];
            title = _flags & 2 ? _tried ? @"That’s the one" : @"Open it from anywhere" : @"The shortcut is taken";
            line = _flags & 2 ? _tried ? @"It works in every app. Press it again to hide Bloodcast." : @"Press the keys now to try it." : @"Another app uses it. Open Bloodcast from Applications for now.";
            break;
        case stepLook:
            title = @"Make it yours";
            line = @"You can change both later in Settings.";
            [self buildLook];
            break;
        case stepAccess:
            _allowed = accessAllowed();
            title = _allowed ? @"Bloodcast can paste for you" : @"Let Bloodcast paste for you";
            line = _allowed ? @"All of this works now." : @"macOS asks you to add Bloodcast to a list first.";
            if (!_allowed) next = @"Allow…";
            [self buildAccess];
            break;
        case stepExtensions:
            title = @"Use Raycast extensions?";
            line = @"Add tools from the Raycast Store. Not all of them run yet. Downloads about 20 MB.";
            next = @"Use Extensions";
            [self buildExtensions];
            break;
        default:
            title = @"You’re ready";
            line = @"Pick one to try it, or start with your own.";
            next = @"Start Searching";
            [self buildReady];
    }
    _title = centered(title, 66, 26, NSFontWeightMedium, NSColor.labelColor);
    _line = centered(line, 36, 14, NSFontWeightRegular, ink(0.62));
    [_page addSubview:_title];
    [_page addSubview:_line];
    [_body addSubview:_page];
    _next.title = next;
    NSSize size = _next.intrinsicContentSize;
    _next.frame = NSMakeRect(guideWidth - 24 - size.width, 24, size.width, 36);
    _next.needsDisplay = YES;
    _skip.hidden = step != stepExtensions && (step != stepAccess || _allowed);
    [_skip setFrameOrigin:NSMakePoint(NSMinX(_next.frame) - NSWidth(_skip.frame) - 6, 24)];
    _back.hidden = step == stepWelcome;
    [_back setFrameOrigin:NSMakePoint(24, 24)];
    CGFloat x = guideWidth / 2 - (stepCount * 12 + 8) / 2;
    [NSAnimationContext beginGrouping];
    NSAnimationContext.currentContext.duration = direction && !reduceMotion() ? 0.22 : 0;
    for (NSInteger i = 0; i < stepCount; i++) {
        CGFloat width = i == step ? 18 : 6;
        _dots[i].animator.frame = NSMakeRect(x, 39, width, 6);
        [_window.appearance performAsCurrentDrawingAppearance:^{
            self.dots[i].layer.backgroundColor = [NSColor.labelColor colorWithAlphaComponent:i == step ? 0.8 : 0.22].CGColor;
        }];
        x += width + 6;
    }
    [NSAnimationContext endGrouping];
    [_window makeFirstResponder:nil];
    if (direction) arrive(_page, direction * 26, 0, 0.26);
    NSAccessibilityPostNotificationWithUserInfo(_window, NSAccessibilityAnnouncementRequestedNotification,
        @{NSAccessibilityAnnouncementKey:[NSString stringWithFormat:@"%@. %@", title, line], NSAccessibilityPriorityKey:@(NSAccessibilityPriorityHigh)});
}
- (void)buildDemo {
    NSImageView *mark = [NSImageView imageViewWithImage:[[NSImage alloc] initWithContentsOfFile:resource(@"icons/bloodcast.png")] ?: NSApp.applicationIconImage];
    mark.frame = NSMakeRect(guideWidth / 2 - 38, stageHeight - 80, 76, 76);
    [_stage addSubview:mark];
    NSView *panel = plate(NSMakeRect(90, 4, guideWidth - 180, 190));
    [_stage addSubview:panel];
    _typed = label(@"", NSMakeRect(18, 148, 460, 24), 17, NSFontWeightRegular, NSColor.labelColor);
    [panel addSubview:_typed];
    _result = [[NSView alloc] initWithFrame:NSMakeRect(0, 8, 500, 126)];
    _result.wantsLayer = YES;
    [panel addSubview:_result];
    _demo = 0;
    [self playDemo];
}
- (NSArray *)demos {
    return @[@[@"what is $12 to dkk", @[@"$12", @"US Dollar", @"83.87 kr", @"Danish Krone"]],
             @[@"make it dark", @[@"sun", @"Toggle System Appearance"]],
             @[@"5pm london in tokyo", @[@"17:00", @"London", @"02:00", @"Tokyo · Tomorrow"]],
             @[@"put this window on the left", @[@"window", @"Left Half"]]];
}
- (void)playDemo {
    NSArray *demo = self.demos[_demo % self.demos.count];
    NSString *text = demo[0];
    _result.subviews = @[];
    if (reduceMotion()) {
        _typed.stringValue = text;
        [self reveal:demo[1]];
        return;
    }
    _typed.stringValue = @"";
    __block NSUInteger at = 0;
    __weak Guide *weak = self;
    _typing = [NSTimer scheduledTimerWithTimeInterval:0.055 repeats:YES block:^(NSTimer *timer) {
        Guide *me = weak;
        if (!me) { [timer invalidate]; return; }
        at++;
        if (at <= text.length) me.typed.stringValue = [text substringToIndex:at];
        if (at == text.length + 3) [me reveal:demo[1]];
        if (at < text.length + 48) return;
        me.demo++;
        [timer invalidate];
        [me playDemo];
    }];
}
- (void)reveal:(NSArray<NSString *> *)answer {
    NSView *view;
    if (answer.count == 4) {
        view = answerCard(answer, 500);
        NSView *base = plate(NSMakeRect(cardInset, 0, 500 - cardInset * 2, cardHeight));
        [view addSubview:base positioned:NSWindowBelow relativeTo:nil];
        [view setFrameOrigin:NSMakePoint(0, 10)];
        [base setFrameOrigin:NSMakePoint(cardInset, cardGap)];
    } else {
        view = plate(NSMakeRect(10, 76, 480, 44));
        ((NSBox *)view).cornerRadius = 10;
        NSImageView *picture = [NSImageView imageViewWithImage:icon(resource([NSString stringWithFormat:@"icons/%@.png", answer[0]]), [answer[0] isEqual:@"sun"] ? 0x81858e : 0x398fdf)];
        picture.frame = NSMakeRect(9, 10, 24, 24);
        [view addSubview:picture];
        [view addSubview:label(answer[1], NSMakeRect(43, 13, 300, 18), 13, NSFontWeightMedium, NSColor.labelColor)];
        NSTextField *key = label(@"↵", NSMakeRect(440, 13, 28, 18), 13, NSFontWeightRegular, ink(0.55));
        key.alignment = NSTextAlignmentRight;
        [view addSubview:key];
    }
    [_result addSubview:view];
    arrive(_result, 0, -6, 0.2);
}
- (void)buildShortcut {
    BOOL control = (_flags & 8) != 0;
    NSMutableArray *caps = [NSMutableArray new];
    NSArray *keys = control ? @[@[@"⌃", @"control", @104], @[@"⌥", @"option", @104], @[@"", @"space", @260]] : @[@[@"⌥", @"option", @112], @[@"", @"space", @300]];
    CGFloat width = -14;
    for (NSArray *key in keys) width += [key[2] doubleValue] + 14;
    CGFloat x = (guideWidth - width) / 2;
    for (NSArray *key in keys) {
        Keycap *cap = [[Keycap alloc] initWithFrame:NSMakeRect(x, stageHeight / 2 - 50, [key[2] doubleValue], 96)];
        cap.wantsLayer = YES;
        cap.symbol = [key[0] length] ? key[0] : nil;
        cap.name = key[1];
        cap.pressed = _tried;
        [_stage addSubview:cap];
        [caps addObject:cap];
        x += NSWidth(cap.frame) + 14;
    }
    _caps = caps;
}
- (BOOL)heard:(NSEvent *)event {
    if (event.window != _window || _step != stepShortcut || _tried) return NO;
    if (event.type == NSEventTypeFlagsChanged) {
        for (Keycap *cap in _caps) {
            if ([cap.name isEqual:@"option"]) cap.pressed = (event.modifierFlags & NSEventModifierFlagOption) != 0;
            if ([cap.name isEqual:@"control"]) cap.pressed = (event.modifierFlags & NSEventModifierFlagControl) != 0;
        }
    }
    if (event.keyCode == kVK_Space && event.type != NSEventTypeFlagsChanged) {
        _caps.lastObject.pressed = event.type == NSEventTypeKeyDown;
        return YES;
    }
    return NO;
}
- (void)pressed {
    if (_step != stepShortcut || _tried) return;
    _tried = YES;
    for (Keycap *cap in _caps) cap.pressed = YES;
    _title.stringValue = @"That’s the one";
    _line.stringValue = @"It works in every app. Press it again to hide Bloodcast.";
    arrive(_title, 0, -5, 0.2);
    NSAccessibilityPostNotificationWithUserInfo(_window, NSAccessibilityAnnouncementRequestedNotification,
        @{NSAccessibilityAnnouncementKey:_title.stringValue, NSAccessibilityPriorityKey:@(NSAccessibilityPriorityHigh)});
}
- (void)buildLook {
    NSMutableArray *looks = [NSMutableArray new];
    for (NSInteger i = 0; i < 2; i++) {
        LookChoice *look = [[LookChoice alloc] initWithFrame:NSMakeRect(66 + i * 280, 78, 268, 186)];
        look.light = i == 1;
        look.chosen = _light == look.light;
        look.target = self;
        look.action = @selector(chooseLook:);
        look.bordered = NO;
        look.focusRingType = NSFocusRingTypeNone;
        look.accessibilityLabel = i ? @"Light" : @"Dark";
        look.accessibilityRole = NSAccessibilityRadioButtonRole;
        [_stage addSubview:look];
        [looks addObject:look];
    }
    _looks = looks;
    NSView *row = plate(NSMakeRect(71, 4, guideWidth - 142, 58));
    [row addSubview:label(@"Clipboard history", NSMakeRect(18, 30, 340, 18), 13, NSFontWeightMedium, NSColor.labelColor)];
    [row addSubview:label(@"Remembers what you copy. It stays in memory on this Mac.", NSMakeRect(18, 11, 400, 17), 12, NSFontWeightRegular, ink(0.62))];
    _history = [NSSwitch new];
    _history.state = _keepHistory ? NSControlStateValueOn : NSControlStateValueOff;
    _history.target = self;
    _history.action = @selector(toggleHistory:);
    [_history setAccessibilityLabel:@"Clipboard history"];
    NSSize size = _history.intrinsicContentSize;
    _history.frame = NSMakeRect(NSWidth(row.frame) - size.width - 18, (58 - size.height) / 2, size.width, size.height);
    [row addSubview:_history];
    [_stage addSubview:row];
}
- (void)chooseLook:(LookChoice *)sender {
    _light = sender.light;
    [self show:stepLook from:0];
}
- (void)toggleHistory:(NSSwitch *)sender { _keepHistory = sender.state == NSControlStateValueOn; }
- (void)buildAccess {
    NSArray *uses = @[@[@"clipboard", @"Paste", @"Emoji, snippets and clipboard entries", @0x9562df], @[@"text-box", @"Expand snippets", @"While you type in any app", @0xe49728],
                      @[@"window", @"Arrange windows", @"Move and resize them", @0x398fdf], @[@"sparkles", @"Read selected text", @"For AI commands", @0xf0a92e]];
    for (NSUInteger i = 0; i < uses.count; i++) {
        NSView *row = plate(NSMakeRect(110, stageHeight - 79 - i * 54, guideWidth - 220, 48));
        ((NSBox *)row).cornerRadius = 12;
        NSImageView *picture = [NSImageView imageViewWithImage:icon(resource([NSString stringWithFormat:@"icons/%@.png", uses[i][0]]), [uses[i][3] unsignedIntValue])];
        picture.frame = NSMakeRect(12, 12, 24, 24);
        [row addSubview:picture];
        [row addSubview:label(uses[i][1], NSMakeRect(48, 15, 170, 18), 13, NSFontWeightMedium, NSColor.labelColor)];
        NSTextField *note = label(uses[i][2], NSMakeRect(190, 15, 256, 18), 12, NSFontWeightRegular, ink(0.55));
        note.alignment = NSTextAlignmentRight;
        [row addSubview:note];
        [_stage addSubview:row];
    }
}
- (void)buildExtensions {
    NSArray *names = @[@"json-format", @"list-randomizer", @"url-tools", @"dice-and-coin", @"unix-timestamp", @"random-color",
                       @"code-review-emojis", @"thermo-convert", @"number-formatter", @"decimal-2-time", @"http-status-codes", @"percentage-calculator"];
    CGFloat side = 72, gap = 18, x = (guideWidth - (side * 6 + gap * 5)) / 2;
    for (NSUInteger i = 0; i < names.count; i++) {
        NSString *folder = resource([NSString stringWithFormat:@"bridge/store/%@/assets", names[i]]);
        NSString *file = [[NSFileManager.defaultManager contentsOfDirectoryAtPath:folder error:nil] sortedArrayUsingSelector:@selector(compare:)].firstObject;
        NSImageView *tile = [[NSImageView alloc] initWithFrame:NSMakeRect(x + (i % 6) * (side + gap), stageHeight / 2 + 9 - (i / 6) * (side + gap), side, side)];
        tile.image = file ? [[NSImage alloc] initWithContentsOfFile:[folder stringByAppendingPathComponent:file]] : nil;
        tile.imageScaling = NSImageScaleProportionallyUpOrDown;
        tile.wantsLayer = YES;
        tile.layer.cornerRadius = 16;
        tile.layer.cornerCurve = kCACornerCurveContinuous;
        tile.layer.masksToBounds = YES;
        [_stage addSubview:tile];
        if (reduceMotion()) continue;
        CABasicAnimation *grow = [CABasicAnimation animationWithKeyPath:@"opacity"];
        grow.fromValue = @0;
        grow.toValue = @1;
        grow.beginTime = [tile.layer convertTime:CACurrentMediaTime() fromLayer:nil] + 0.08 + (i % 6 + i / 6) * 0.035;
        grow.duration = 0.22;
        grow.fillMode = kCAFillModeBackwards;
        [tile.layer addAnimation:grow forKey:@"grow"];
    }
}
- (void)buildReady {
    NSArray *ideas = @[@[@"calculator", @"what is $100 in euro", @"Answers and conversions", @0xf19a39], @[@"clock", @"5pm london in tokyo", @"Time zones and dates", @0xd88a34],
                       @[@"emoji-smile", @"search emoji", @"Find one by what it means", @0xf0a92e], @[@"pen", @"take a note", @"Notes saved as Markdown", @0xe49728], @[@"window", @"put this window on the left", @"Move windows around", @0x398fdf]];
    for (NSUInteger i = 0; i < ideas.count; i++) {
        HoverButton *row = [HoverButton buttonWithTitle:@"" target:self action:@selector(tryIdea:)];
        row.frame = NSMakeRect(110, stageHeight - 52 - i * 54, guideWidth - 220, 48);
        row.bordered = NO;
        row.focusRingType = NSFocusRingTypeNone;
        row.identifier = ideas[i][1];
        row.accessibilityLabel = [NSString stringWithFormat:@"Try %@", ideas[i][1]];
        row.layer.cornerRadius = 12;
        NSImageView *picture = [NSImageView imageViewWithImage:icon(resource([NSString stringWithFormat:@"icons/%@.png", ideas[i][0]]), [ideas[i][3] unsignedIntValue])];
        picture.frame = NSMakeRect(12, 12, 24, 24);
        [row addSubview:picture];
        [row addSubview:label(ideas[i][1], NSMakeRect(48, 15, 230, 18), 13, NSFontWeightMedium, NSColor.labelColor)];
        NSTextField *note = label(ideas[i][2], NSMakeRect(250, 15, 196, 18), 12, NSFontWeightRegular, ink(0.55));
        note.alignment = NSTextAlignmentRight;
        [row addSubview:note];
        [_stage addSubview:row];
    }
}
- (void)goBack:(id)sender { if (_step > 0) [self show:_step - 1 from:-1]; }
- (void)goNext:(id)sender {
    if (_step == stepReady) { [self finish:nil]; return; }
    if (_step == stepAccess && !_allowed) { openPermissionGuide(PermissionAccess); return; }
    if (_step == stepExtensions) { _extensions = YES; emit(39 | 256); }
    [self show:_step + 1 from:1];
}
- (void)decline:(id)sender {
    if (_step == stepAccess) {
        closePermissionGuide();
        [self show:stepExtensions from:1];
        return;
    }
    _extensions = NO;
    emit(39);
    [self show:stepReady from:1];
}
- (void)tryIdea:(NSButton *)sender { [self finish:sender.identifier]; }
- (void)finish:(NSString *)query {
    [self close];
    app.accepted = YES;
    emit(24 | (_light ? 256 : 0) | (_keepHistory ? 512 : 0) | (_extensions ? 2048 : 0));
    if (query) [app.events addObject:query];
    [_window close];
    guide = nil;
}
@end

BOOL heardShortcut(void) {
    if (!guide.window.visible) return NO;
    [guide pressed];
    return YES;
}

void leaveGuide(void) {
    [guide close];
    guide = nil;
}

void welcomePermissionsChanged(void) {
    if (guide.step == stepAccess && guide.allowed != accessAllowed()) [guide show:stepAccess from:0];
}

void bc_welcome(uint32_t flags, uint32_t light, uint32_t history, const uint8_t *logo, size_t len) {
    (void)logo;
    (void)len;
    @autoreleasepool {
        [guide close];
        guide = [Guide new];
        guide.flags = flags;
        guide.light = light;
        guide.keepHistory = history;
        guide.extensions = (flags & 256) != 0;
        [guide open];
    }
}
