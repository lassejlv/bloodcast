#import "Launcher.h"
#import "ShortcutKey.h"

static const CGFloat rowHeight = 30, searchHeight = 40;

@interface GlassMenu ()
@property NSArray<NSMenuItem *> *every, *items;
@property NSMutableArray<NSButton *> *buttons;
@property NSInteger current;
@property NSString *prefix, *query;
@property NSTimeInterval lastKey;
@property BOOL above, pictures, searchable;
@property NSPoint edge;
@property CGFloat width;
@property NSView *list;
@property NSScrollView *scroll;
@property NSTextField *search;
@property NSView *caret;
@end

@implementation GlassMenu
- (BOOL)canBecomeKeyWindow { return NO; }
static BOOL selectable(NSMenuItem *item) { return item.action != NULL; }
static NSString *keysText(NSMenuItem *item) {
    NSString *key = item.keyEquivalent;
    if (!key.length) return nil;
    NSEventModifierFlags flags = item.keyEquivalentModifierMask;
    NSDictionary *names = @{@"\r":@"↵", @"\b":@"⌫", @"\x7f":@"⌦", @"\t":@"⇥", @" ":@"Space", @"\x1b":@"⎋", @"\uF700":@"↑", @"\uF701":@"↓", @"\uF702":@"←", @"\uF703":@"→"};
    return [@[flags & NSEventModifierFlagControl ? @"⌃" : @"", flags & NSEventModifierFlagOption ? @"⌥" : @"", flags & NSEventModifierFlagShift ? @"⇧" : @"",
              flags & NSEventModifierFlagCommand ? @"⌘" : @"", names[key] ?: key.uppercaseString] componentsJoinedByString:@""];
}
/**
 * number pressed with cmd, by key position so it works on every layout
 *
 * @param event key down
 *
 * @returns 1 to 9, or 0 when not a digit
 */
static NSInteger digit(NSEvent *event) {
    static const unsigned short row[] = {kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9};
    static const unsigned short pad[] = {kVK_ANSI_Keypad1, kVK_ANSI_Keypad2, kVK_ANSI_Keypad3, kVK_ANSI_Keypad4, kVK_ANSI_Keypad5, kVK_ANSI_Keypad6, kVK_ANSI_Keypad7, kVK_ANSI_Keypad8, kVK_ANSI_Keypad9};
    for (NSInteger i = 0; i < 9; i++)
        if (event.keyCode == row[i] || event.keyCode == pad[i]) return i + 1;
    return 0;
}
static BOOL matches(NSMenuItem *item, NSArray<NSString *> *words) {
    for (NSString *word in words)
        if ([item.title rangeOfString:word options:NSCaseInsensitiveSearch | NSDiacriticInsensitiveSearch].location == NSNotFound) return NO;
    return YES;
}
- (void)step:(NSInteger)by {
    NSInteger count = _items.count, next = _current;
    if (![_items indexesOfObjectsPassingTest:^BOOL(NSMenuItem *item, NSUInteger i, BOOL *stop) { return selectable(item); }].count) return;
    do next = (next + by + count) % count; while (!selectable(_items[next]));
    [self focusItem:next scroll:YES];
}
- (void)focusItem:(NSInteger)index scroll:(BOOL)scroll {
    if (_current >= 0 && _current != index) shade(_buttons[_current], _buttons[_current].layer, 0);
    _current = index;
    NSButton *row = _buttons[index];
    shade(row, row.layer, 0.13);
    if (scroll) [row scrollRectToVisible:row.bounds];
}
- (void)choose:(NSInteger)number {
    for (NSInteger i = 0; i < (NSInteger)_items.count; i++)
        if (selectable(_items[i]) && !--number) {
            emit((uint32_t)_items[i].tag);
            return;
        }
}
- (void)blink {
    [_caret.layer removeAllAnimations];
    if (reduceMotion()) return;
    CAKeyframeAnimation *blink = [CAKeyframeAnimation animationWithKeyPath:@"opacity"];
    blink.values = @[@1, @0];
    blink.keyTimes = @[@0, @0.5];
    blink.calculationMode = kCAAnimationDiscrete;
    blink.duration = 1.06;
    blink.beginTime = CACurrentMediaTime() + 0.5;
    blink.repeatCount = HUGE_VALF;
    [_caret.layer addAnimation:blink forKey:@"blink"];
}
- (void)type:(NSString *)query {
    if ([query isEqual:_query]) return;
    _query = query;
    [self reload];
    [self step:1];
}
- (BOOL)edit:(NSEvent *)event {
    NSEventModifierFlags held = event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption);
    if (event.keyCode == kVK_Delete) {
        if (!_query.length) return YES;
        if (held & NSEventModifierFlagOption) {
            NSString *kept = [_query stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
            NSRange space = [kept rangeOfCharacterFromSet:NSCharacterSet.whitespaceCharacterSet options:NSBackwardsSearch];
            [self type:space.location == NSNotFound ? @"" : [kept substringToIndex:space.location + 1]];
        } else [self type:[_query substringToIndex:[_query rangeOfComposedCharacterSequenceAtIndex:_query.length - 1].location]];
        return YES;
    }
    NSString *typed = event.characters;
    if (held & (NSEventModifierFlagCommand | NSEventModifierFlagControl) || !typed.length) return NO;
    unichar first = [typed characterAtIndex:0];
    if ([typed rangeOfCharacterFromSet:NSCharacterSet.controlCharacterSet].location != NSNotFound || (first >= 0xF700 && first <= 0xF8FF)) return NO;
    if (!_query.length && ![typed stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet].length) return YES;
    [self type:[_query stringByAppendingString:typed]];
    return YES;
}
- (BOOL)handleKey:(NSEvent *)event {
    NSInteger count = _items.count;
    if (event.modifierFlags & NSEventModifierFlagCommand) {
        NSEventModifierFlags held = shortcutModifiers(event);
        if (held == NSEventModifierFlagCommand && digit(event)) {
            [self choose:digit(event)];
            return !app.events.count;
        }
        if (_searchable && held == NSEventModifierFlagCommand && event.keyCode == kVK_Delete) {
            [self type:@""];
            return YES;
        }
        NSString *key = shortcutKey(event);
        if (held == NSEventModifierFlagCommand && [key isEqual:@"q"]) return YES;
        if (_searchable && held == NSEventModifierFlagCommand && [key isEqual:@"v"]) {
            NSString *pasted = [[NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString] componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet].firstObject;
            if (pasted.length) [self type:[_query stringByAppendingString:pasted]];
            return YES;
        }
        if (held != NSEventModifierFlagCommand || (![key isEqual:@"p"] && ![key isEqual:@"k"])) [NSApp sendEvent:event];
        return NO;
    }
    switch (event.keyCode) {
        case kVK_Escape:
            if (!_query.length) return NO;
            [self type:@""];
            break;
        case kVK_Return: case kVK_ANSI_KeypadEnter:
            if (_current < 0) break;
            emit((uint32_t)_items[_current].tag);
            return NO;
        case kVK_Space:
            if (_searchable) { [self edit:event]; break; }
            if (_current < 0) break;
            emit((uint32_t)_items[_current].tag);
            return NO;
        case kVK_UpArrow: [self step:-1]; break;
        case kVK_Tab: case kVK_DownArrow: [self step:1]; break;
        case kVK_Home: _current = count - 1; [self step:1]; break;
        case kVK_End: _current = 0; [self step:-1]; break;
        default: {
            if (_searchable) { [self edit:event]; break; }
            NSString *key = event.charactersIgnoringModifiers.lowercaseString;
            if (!key.length) break;
            _prefix = event.timestamp - _lastKey < 0.65 && _prefix ? [_prefix stringByAppendingString:key] : key;
            _lastKey = event.timestamp;
            for (NSInteger i = 0; i < count; i++) {
                if (selectable(_items[i]) && [_items[i].title.lowercaseString hasPrefix:_prefix]) {
                    [self focusItem:i scroll:YES];
                    break;
                }
            }
        }
    }
    return YES;
}
/** filter items by the query and lay the rows out again */
- (void)reload {
    NSArray<NSString *> *words = [[_query componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceCharacterSet]
        filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"length > 0"]];
    _items = words.count ? [_every objectsAtIndexes:[_every indexesOfObjectsPassingTest:^BOOL(NSMenuItem *item, NSUInteger i, BOOL *stop) {
        return selectable(item) && matches(item, words);
    }]] : _every;
    _buttons = [NSMutableArray new];
    _current = -1;
    CGFloat contentHeight = 0;
    for (NSMenuItem *item in _items) contentHeight += item.separatorItem ? 11 : selectable(item) ? rowHeight : 24;
    if (!_items.count) contentHeight = rowHeight;
    CGFloat field = _searchable ? searchHeight : 0, visible = MIN(contentHeight, 12 * rowHeight), height = visible + 12 + field;
    NSRect frame = NSMakeRect(_edge.x, _above ? _edge.y : _edge.y - height, _width, height);
    [self setFrame:[app.window convertRectToScreen:frame] display:NO];
    _scroll.frame = NSMakeRect(6, field + 6, _width - 12, visible);
    _scroll.hasVerticalScroller = contentHeight > visible;
    _list = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, _scroll.contentSize.width, contentHeight)];
    NSFont *font = [NSFont systemFontOfSize:13];
    CGFloat top = contentHeight;
    for (NSMenuItem *item in _items) {
        CGFloat tall = item.separatorItem ? 11 : selectable(item) ? rowHeight : 24;
        top -= tall;
        NSButton *button = [NSButton buttonWithTitle:@"" target:app action:@selector(button:)];
        button.frame = NSMakeRect(0, top, _list.frame.size.width, tall);
        if (!selectable(item)) {
            button.bordered = NO;
            button.enabled = NO;
            NSBox *rule = [[NSBox alloc] initWithFrame:NSMakeRect(10, 5, NSWidth(button.frame) - 20, 1)];
            rule.boxType = NSBoxSeparator;
            [button addSubview:item.separatorItem ? rule : label(item.title, NSMakeRect(10, 3, NSWidth(button.frame) - 20, 15), 11, NSFontWeightMedium, subdued())];
            [_buttons addObject:button];
            [_list addSubview:button];
            continue;
        }
        button.tag = item.tag;
        button.bordered = NO;
        button.wantsLayer = YES;
        button.layer.cornerRadius = 11;
        [button setAccessibilityLabel:item.title];
        CGFloat inset = (_above ? 10 : 27) + (_pictures ? 24 : 0);
        NSString *keys = item.state == NSControlStateValueOn ? nil : keysText(item);
        CGFloat room = _above ? MAX(42, ceil([keys ?: @"" sizeWithAttributes:@{NSFontAttributeName:font}].width) + 18) : 10;
        BOOL destructive = [item.representedObject[@"destructive"] boolValue];
        [button addSubview:label(item.title, NSMakeRect(inset, 6, button.frame.size.width - inset - room, 18), 13, NSFontWeightRegular, destructive ? NSColor.systemRedColor : NSColor.labelColor)];
        if (_pictures) {
            NSImageView *mark = [[NSImageView alloc] initWithFrame:NSMakeRect(inset - 24, 7, 16, 16)];
            mark.imageScaling = NSImageScaleProportionallyDown;
            mark.contentTintColor = NSColor.labelColor;
            [mark bind:NSValueBinding toObject:item withKeyPath:@"image" options:nil];
            [button addSubview:mark];
        }
        if (item.state == NSControlStateValueOn) {
            [button setAccessibilitySelected:YES];
            [button addSubview:label(@"✓", NSMakeRect(8, 6, 17, 18), 13, NSFontWeightMedium, NSColor.labelColor)];
        } else if (keys.length) {
            NSTextField *hint = label(keys, NSMakeRect(button.frame.size.width - room, 6, room - 8, 18), 13, NSFontWeightMedium, subdued());
            hint.alignment = NSTextAlignmentRight;
            [button addSubview:hint];
        }
        [_buttons addObject:button];
        [_list addSubview:button];
    }
    if (!_items.count) {
        NSTextField *none = label(@"No Results", NSMakeRect(0, 6, _list.frame.size.width, 18), 13, NSFontWeightRegular, subdued());
        none.alignment = NSTextAlignmentCenter;
        [_list addSubview:none];
    }
    _scroll.documentView = _list;
    [_list scrollPoint:NSMakePoint(0, contentHeight)];
    if (!_searchable) return;
    _search.stringValue = _query.length ? _query : @"Search for actions…";
    _search.textColor = _query.length ? NSColor.labelColor : subdued();
    CGFloat typed = _query.length ? ceil([_query sizeWithAttributes:@{NSFontAttributeName:_search.font}].width) : 0;
    _caret.frame = NSMakeRect(MIN(NSMinX(_search.frame) + typed, NSMaxX(_search.frame)), 12, 1.5, 16);
    [self blink];
}
- (void)present:(NSMenu *)menu from:(NSButton *)anchor {
    BOOL leading = anchor == app.launcherMenu;
    _above = leading || anchor == app.actions;
    _searchable = anchor == app.actions;
    _every = menu.itemArray;
    _query = @"";
    _width = _above ? 232 : 188;
    NSFont *font = [NSFont systemFontOfSize:13];
    for (NSMenuItem *item in _every) _pictures |= item.representedObject[@"image"] != nil || (!_above && item.image);
    for (NSMenuItem *item in _every) {
        CGFloat keys = ceil([keysText(item) ?: @"" sizeWithAttributes:@{NSFontAttributeName:font}].width);
        _width = MAX(_width, MIN(380, ceil([item.title sizeWithAttributes:@{NSFontAttributeName:font}].width) + MAX(60, keys + 40) + (_pictures ? 24 : 0)));
    }
    if (_searchable) _width = MAX(_width, 280);
    NSRect buttonFrame = [anchor convertRect:anchor.bounds toView:nil];
    _edge = _above ? NSMakePoint(leading ? pillMargin : panelWidth - pillMargin - _width, pillHeight + 2 * pillMargin)
                   : NSMakePoint(NSMaxX(buttonFrame) - _width, NSMinY(buttonFrame) - 6);
    self.appearance = app.window.appearance;
    self.backgroundColor = NSColor.clearColor;
    self.opaque = NO;
    self.hasShadow = YES;
    self.hidesOnDeactivate = NO;
    self.acceptsMouseMovedEvents = YES;
    self.animationBehavior = NSWindowAnimationBehaviorNone;
    self.releasedWhenClosed = NO;
    NSGlassEffectView *surface = [[NSGlassEffectView alloc] initWithFrame:NSMakeRect(0, 0, _width, 100)];
    surface.style = NSGlassEffectViewStyleRegular;
    surface.cornerRadius = 18;
    surface.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    NSView *content = [[NSView alloc] initWithFrame:surface.bounds];
    content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    _scroll = [[NSScrollView alloc] initWithFrame:NSInsetRect(content.bounds, 6, 6)];
    _scroll.drawsBackground = NO;
    _scroll.scrollerStyle = NSScrollerStyleOverlay;
    _scroll.verticalScroller.controlSize = NSControlSizeSmall;
    _scroll.autohidesScrollers = YES;
    [content addSubview:_scroll];
    if (_searchable) {
        NSBox *rule = [[NSBox alloc] initWithFrame:NSMakeRect(0, searchHeight, _width, 1)];
        rule.boxType = NSBoxSeparator;
        _search = label(@"", NSMakeRect(16, 11, _width - 32, 18), 13, NSFontWeightRegular, subdued());
        _search.lineBreakMode = NSLineBreakByTruncatingHead;
        _caret = [[NSView alloc] initWithFrame:NSZeroRect];
        _caret.wantsLayer = YES;
        _caret.layer.cornerRadius = 0.75;
        [app.window.effectiveAppearance performAsCurrentDrawingAppearance:^{ self.caret.layer.backgroundColor = NSColor.controlAccentColor.CGColor; }];
        [content addSubview:rule];
        [content addSubview:_search];
        [content addSubview:_caret];
    }
    surface.contentView = content;
    self.contentView = surface;
    [self reload];
    NSInteger checked = [_items indexOfObjectPassingTest:^BOOL(NSMenuItem *item, NSUInteger i, BOOL *stop) { return selectable(item) && item.state == NSControlStateValueOn; }];
    if (checked != NSNotFound) [self focusItem:checked scroll:YES];
    else [self step:1];
    [app.window addChildWindow:self ordered:NSWindowAbove];
    arrive(surface, 0, _above ? -6 : 6, 0.16);
    while (app.window.keyWindow && !app.events.count) {
        @autoreleasepool {
            NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.25] inMode:NSDefaultRunLoopMode dequeue:YES];
            if (!e) continue;
            if (e.type == NSEventTypeKeyDown) {
                if (![self handleKey:e]) break;
                continue;
            }
            if ((e.type == NSEventTypeLeftMouseDown || e.type == NSEventTypeRightMouseDown) && e.window != self) {
                if (e.window == app.window) {
                    NSView *hit = [app.body hitTest:e.locationInWindow];
                    if (hit != anchor && (hit == app.platform || hit == app.filter || hit == app.actions || hit == app.launcherMenu))
                        [NSApp postEvent:e atStart:YES];
                }
                break;
            }
            if (e.type == NSEventTypeMouseMoved && e.window == self) {
                NSPoint point = [_list convertPoint:e.locationInWindow fromView:nil];
                for (NSInteger i = 0; i < (NSInteger)_items.count; i++)
                    if (NSPointInRect(point, _buttons[i].frame) && selectable(_items[i]) && i != _current) [self focusItem:i scroll:NO];
            }
            if (e.window == self || e.type != NSEventTypeScrollWheel) [NSApp sendEvent:e];
            [NSApp updateWindows];
        }
    }
    [app.window removeChildWindow:self];
    self.ignoresMouseEvents = YES;
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
        context.duration = reduceMotion() ? 0 : 0.08;
        self.animator.alphaValue = 0;
    } completionHandler:^{ [self orderOut:nil]; }];
}
@end

void bc_action(uint32_t index, const uint8_t *label, size_t len, uint32_t filter) {
    @autoreleasepool {
        if (!app.menu) app.menu = [NSMenu new];
        NSArray *actions = filter ? nil : extensionActions();
        NSDictionary *action = index < actions.count ? actions[index] : nil;
        NSString *section = action[@"section"] ?: @"", *before = index && index <= actions.count ? actions[index - 1][@"section"] ?: @"" : @"";
        if (action && ![section isEqual:before] && section.length) [app.menu addItem:[NSMenuItem sectionHeaderWithTitle:section]];
        else if (action && ![section isEqual:before]) [app.menu addItem:NSMenuItem.separatorItem];
        NSMenuItem *item = [app.menu addItemWithTitle:str(label, len) action:@selector(button:) keyEquivalent:index || filter ? @"" : @"\r"];
        if (!index && !filter) item.keyEquivalentModifierMask = formVisible() ? NSEventModifierFlagCommand : 0;
        if (action) describeAction(item, action);
        if (filter && extensionChoice(index)) describeImage(item, extensionChoice(index), nil);
        item.target = app;
        item.tag = (filter ? 32 : 13) | (index << 8);
        if (filter && [item.title isEqual:app.filter.identifier]) item.state = NSControlStateValueOn;
    }
}

void bc_menu(uint32_t filter) {
    @autoreleasepool {
        [app showMenuFrom:filter ? app.filter : app.actions];
    }
}
