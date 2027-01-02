#import "Launcher.h"
#import "ShortcutKey.h"

BOOL reduceMotion(void) {
    return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

void arrive(NSView *view, CGFloat dx, CGFloat dy, CFTimeInterval duration) {
    CALayer *layer = view.layer;
    if (!layer || reduceMotion()) return;
    CABasicAnimation *shift = [CABasicAnimation animationWithKeyPath:dx ? @"transform.translation.x" : @"transform.translation.y"];
    shift.fromValue = @(dx ?: dy);
    shift.toValue = @0;
    CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    fade.fromValue = @0;
    fade.toValue = @1;
    shift.duration = duration;
    fade.duration = duration * 0.8;
    shift.timingFunction = fade.timingFunction = [CAMediaTimingFunction functionWithControlPoints:0.2 :0.75 :0.2 :1];
    [layer addAnimation:shift forKey:@"arrival"];
    [layer addAnimation:fade forKey:@"reveal"];
}

static void trackPointer(NSView *view) {
    view.wantsLayer = YES;
    NSTrackingAreaOptions options = NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved |
        NSTrackingActiveAlways | NSTrackingInVisibleRect;
    [view addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:options owner:view userInfo:nil]];
}

void shade(NSView *view, CALayer *layer, CGFloat strength) {
    [view.effectiveAppearance performAsCurrentDrawingAppearance:^{
        CGColorRef color = [NSColor.labelColor colorWithAlphaComponent:strength].CGColor;
        if (layer.backgroundColor && CGColorEqualToColor(layer.backgroundColor, color)) return;
        CABasicAnimation *step = [CABasicAnimation animationWithKeyPath:@"backgroundColor"];
        step.fromValue = (__bridge id)(layer.presentationLayer.backgroundColor ?: layer.backgroundColor ?: NSColor.clearColor.CGColor);
        step.toValue = (__bridge id)color;
        step.duration = strength ? 0.085 : 0.13;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        layer.backgroundColor = color;
        [CATransaction commit];
        if (!reduceMotion()) [layer addAnimation:step forKey:@"hover"];
    }];
}

@implementation HoverButton
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        trackPointer(self);
        self.layer.cornerRadius = 10;
    }
    return self;
}
- (void)setHovering:(BOOL)value {
    if (_hovering == value) return;
    _hovering = value;
    shade(self, self.layer, _restingShade + (value ? 0.06 : 0));
}
- (void)mouseEntered:(NSEvent *)e { self.hovering = YES; }
- (void)mouseMoved:(NSEvent *)e { self.hovering = YES; }
- (void)mouseExited:(NSEvent *)e { self.hovering = NO; }
- (void)viewDidHide { [super viewDidHide]; self.hovering = NO; }
@end

@implementation FooterPill {
    NSView *_surface;
    BOOL _glass;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.wantsLayer = YES;
        _content = [[NSView alloc] initWithFrame:self.bounds];
        _content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [self addSubview:_content];
    }
    return self;
}
- (BOOL)wantsUpdateLayer { return YES; }
- (void)updateLayer {
    self.layer.cornerRadius = pillHeight / 2;
    self.layer.borderWidth = _glass ? 0 : 1;
    self.layer.borderColor = [NSColor.labelColor colorWithAlphaComponent:0.14].CGColor;
    self.layer.backgroundColor = _glass ? NSColor.clearColor.CGColor : NSColor.windowBackgroundColor.CGColor;
}
- (void)useGlass:(BOOL)glass {
    [_surface removeFromSuperview];
    [_content removeFromSuperview];
    _surface = nil;
    if (@available(macOS 26, *)) {
        if (glass) {
            NSGlassEffectView *surface = [[NSGlassEffectView alloc] initWithFrame:self.bounds];
            surface.style = NSGlassEffectViewStyleRegular;
            surface.cornerRadius = pillHeight / 2;
            surface.contentView = _content;
            if (@available(macOS 27, *)) surface.effectIsInteractive = YES;
            _surface = surface;
        }
    }
    _glass = _surface != nil;
    NSView *view = _surface ?: _content;
    view.frame = self.bounds;
    view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [self addSubview:view];
    self.needsDisplay = YES;
}
@end

@implementation Panel
- (BOOL)canBecomeKeyWindow { return YES; }
- (void)sendEvent:(NSEvent *)event {
    if (event.type == NSEventTypeKeyDown) {
        trackRow(nil);
        if (extensionShortcut(event)) return;
        NSString *pressed = app.recording ? pressedShortcut(event, NO) : nil;
        if (pressed) { [app.events addObject:@[@57, pressed]]; return; }
        NSEventModifierFlags held = shortcutModifiers(event);
        if (held & NSEventModifierFlagCommand) {
            if (event.keyCode == kVK_Return) { emit(formVisible() ? 4 : 29); return; }
            if (event.keyCode == kVK_Delete && !formVisible()) { emit(30); return; }
        }
        if (held == NSEventModifierFlagCommand) {
            NSString *key = shortcutKey(event);
            if ([key isEqual:@"k"]) { emit(6); return; }
            if ([key isEqual:@","]) { emit(8); return; }
            if ([key isEqual:@"q"]) return;
            if ([key isEqual:@"w"]) { emit(31); return; }
            if ([key isEqual:@"n"]) { emit(26); return; }
            if ([key isEqual:@"."]) { emit(27); return; }
            if ([key isEqual:@"p"]) { emit(33); return; }
            if ([key isEqual:@"f"]) { emit(28); return; }
            NSDictionary *edit = @{@"x":@"cut:", @"c":@"copy:", @"v":@"paste:", @"a":@"selectAll:", @"z":@"undo:"};
            NSString *selector = edit[key];
            if (selector && [NSApp sendAction:NSSelectorFromString(selector) to:nil from:self]) return;
        } else if (held == (NSEventModifierFlagCommand | NSEventModifierFlagShift)) {
            NSString *typed = [event charactersByApplyingModifiers:held];
            if ([typed isEqual:@","]) { emit(8); return; }
            if ([typed isEqual:@"."]) { emit(27); return; }
            if ([shortcutKey(event) isEqual:@"z"] && [NSApp sendAction:@selector(redo:) to:nil from:self]) return;
        }
        BOOL composing = [self.firstResponder isKindOfClass:NSTextView.class] && [(NSTextView *)self.firstResponder hasMarkedText];
        if (formVisible()) {
            if (event.keyCode == kVK_Escape && !composing) emit(5);
            else [super sendEvent:event];
            return;
        }
        if (scrollExtension(event)) return;
        if ([self.firstResponder isKindOfClass:MarkdownView.class] && !(event.modifierFlags & NSEventModifierFlagCommand)) focusInput();
        if (!composing) {
            switch (event.keyCode) {
                case kVK_LeftArrow: if (app.layout >= 3) { emit(35); return; } break;
                case kVK_RightArrow: if (app.layout >= 3) { emit(36); return; } break;
                case kVK_DownArrow: emit(2); return;
                case kVK_UpArrow: emit(3); return;
                case kVK_Return: case kVK_ANSI_KeypadEnter: emit(4); return;
                case kVK_Escape: emit(5); return;
                case kVK_Tab: emit(7); return;
            }
        }
    }
    [super sendEvent:event];
    if (event.type == NSEventTypeMouseMoved || event.type == NSEventTypeScrollWheel) trackRow(event);
}
@end

@implementation Preferences
- (instancetype)initWithContentRect:(NSRect)rect styleMask:(NSWindowStyleMask)style backing:(NSBackingStoreType)backing defer:(BOOL)defer {
    if ((self = [super initWithContentRect:rect styleMask:style | NSWindowStyleMaskNonactivatingPanel backing:backing defer:defer])) {
        keepColors(self);
        self.hidesOnDeactivate = NO;
        self.floatingPanel = NO;
        self.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace | NSWindowCollectionBehaviorFullScreenAuxiliary;
    }
    return self;
}
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
- (void)sendEvent:(NSEvent *)event {
    if (event.type == NSEventTypeKeyDown) {
        NSEventModifierFlags held = shortcutModifiers(event);
        NSString *key = held == NSEventModifierFlagCommand ? shortcutKey(event) : nil;
        if ([key isEqual:@"s"] && self.save) {
            [self.save performClick:nil];
            return;
        }
        if (event.keyCode == kVK_Escape || [key isEqual:@"w"]) {
            [self performClose:nil];
            return;
        }
        if ([key isEqual:@"q"]) return;
        if ([self.firstResponder isKindOfClass:NSTextView.class]) {
            NSTextView *view = (NSTextView *)self.firstResponder;
            if ([key isEqual:@"a"]) { [view selectAll:nil]; return; }
            if ([key isEqual:@"c"]) { [view copy:nil]; return; }
            if ([key isEqual:@"x"]) { [view cut:nil]; return; }
            if ([key isEqual:@"v"]) { [view pasteAsPlainText:nil]; return; }
            if ([key isEqual:@"z"]) { [view.undoManager undo]; return; }
            if (held == (NSEventModifierFlagCommand | NSEventModifierFlagShift) && [shortcutKey(event) isEqual:@"z"]) {
                [view.undoManager redo];
                return;
            }
        }
    }
    [super sendEvent:event];
}
@end

@implementation Highlight {
    CALayer *_fill;
}
- (NSRect)plate {
    if (!_card) return NSInsetRect(self.bounds, 8, 0);
    return NSMakeRect(cardInset, 0, NSWidth(self.bounds) - cardInset * 2, cardHeight);
}
// Rows fill layers and draw nothing. A drawn row keeps a bitmap of its whole width, and on a Retina
// display Core Animation draws the taller ones on the GPU, which costs about 50 MB for a second.
- (void)drawBackgroundInRect:(NSRect)dirty {}
- (void)drawSelectionInRect:(NSRect)dirty {}
- (void)fillPlate {
    CGFloat strength = _card ? (self.selected ? 0.0975 : 0.05) : self.selected ? 0.10 : 0;
    [self.effectiveAppearance performAsCurrentDrawingAppearance:^{
        [CATransaction begin];
        CATransaction.disableActions = YES;
        self->_fill.backgroundColor = [NSColor.labelColor colorWithAlphaComponent:strength].CGColor;
        [CATransaction commit];
    }];
}
- (void)setSelected:(BOOL)selected {
    [super setSelected:selected];
    [self fillPlate];
}
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    [self fillPlate];
}
- (void)enableHover {
    self.wantsLayer = YES;
    _fill = [CALayer layer];
    _hover = [CALayer layer];
    [self.layer insertSublayer:_fill atIndex:0];
    [self.layer insertSublayer:_hover atIndex:1];
    [self fillPlate];
}
- (void)layout {
    [super layout];
    _fill.frame = _hover.frame = [self plate];
    _fill.cornerRadius = _hover.cornerRadius = _card ? 10 : 8;
}
- (void)setHovering:(BOOL)value {
    if (_hovering == value) return;
    _hovering = value;
    shade(self, _hover, value ? 0.06 : 0);
}
@end

@implementation Results
- (void)mouseExited:(NSEvent *)event { trackRow(nil); }
- (void)rightMouseDown:(NSEvent *)event {
    NSInteger row = [self rowAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    if (row < 0 || ![self.delegate tableView:self shouldSelectRow:row]) return;
    [self selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
    emit(6);
}
@end

void trackRow(NSEvent *event) {
    Results *table = app.table;
    Highlight *target = nil;
    if (event && !app.menu && !app.scroll.hidden) {
        NSPoint point = [table convertPoint:event.locationInWindow fromView:nil];
        NSInteger row = [table rowAtPoint:point];
        if (row >= 0 && NSPointInRect(point, table.visibleRect) && [app tableView:table shouldSelectRow:row])
            target = (Highlight *)[table rowViewAtRow:row makeIfNecessary:NO];
    }
    if (table.hovered == target) return;
    table.hovered.hovering = NO;
    table.hovered = target;
    target.hovering = YES;
}

NSTextField *label(NSString *value, NSRect frame, CGFloat size, NSFontWeight weight, NSColor *color) {
    NSTextField *field = [NSTextField labelWithString:value];
    field.frame = frame;
    field.font = [NSFont systemFontOfSize:size weight:weight];
    field.textColor = color;
    field.lineBreakMode = NSLineBreakByTruncatingTail;
    field.maximumNumberOfLines = 1;
    return field;
}

NSColor *ink(CGFloat alpha) {
    return [NSColor colorWithName:nil dynamicProvider:^NSColor *(NSAppearance *appearance) {
        __block NSColor *color;
        [appearance performAsCurrentDrawingAppearance:^{
            color = [NSColor colorWithCGColor:[NSColor.labelColor colorWithAlphaComponent:alpha].CGColor];
        }];
        return color;
    }];
}

NSColor *subdued(void) { return ink(0.68); }
