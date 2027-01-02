#import "Launcher.h"
#import "ShortcutKey.h"
#import <malloc/malloc.h>
#import <CoreServices/CoreServices.h>
#import <dlfcn.h>

NSString *str(const uint8_t *p, size_t n) {
    return n ? [[NSString alloc] initWithBytes:p length:n encoding:NSUTF8StringEncoding] ?: @"" : @"";
}

static EventHotKeyRef hotKey;
static EventHotKeyRef customKeys[257];

static EventHandlerRef keyHandler;
static void restoreSpotlight(void);

void emit(uint32_t code) { [app.events addObject:@(code)]; }

Controller *app;

static NSButton *button(NSString *title, NSRect frame, NSInteger tag) {
    NSButton *b = [HoverButton buttonWithTitle:title target:app action:@selector(button:)];
    b.tag = tag;
    b.bordered = NO;
    b.focusRingType = NSFocusRingTypeNone;
    [(NSButtonCell *)b.cell setHighlightsBy:NSContentsCellMask];
    b.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    b.frame = frame;
    [app.body addSubview:b];
    return b;
}

static NSButton *footerButton(FooterPill *pill, CGFloat height, NSInteger tag) {
    NSButton *b = button(@"", NSMakeRect(0, (pillHeight - height) / 2, height, height), tag);
    b.layer.cornerRadius = height / 2;
    [pill.content addSubview:b];
    return b;
}

static void underlapFooter(NSScrollView *scroll) {
    scroll.wantsLayer = YES;
    scroll.automaticallyAdjustsContentInsets = NO;
    scroll.contentInsets = NSEdgeInsetsMake(0, 0, footerInset, 0);
}

// Matching the display's own profile costs up to 9 MB of conversion tables, which stay after the
// window closes. The colours here are sRGB already.
void keepColors(NSWindow *window) { window.colorSpace = NSColorSpace.sRGBColorSpace; }

static NSImage *panelMask(void) {
    CGFloat side = panelRadius * 2 + 1;
    NSImage *mask = [NSImage imageWithSize:NSMakeSize(side, side) flipped:NO drawingHandler:^BOOL(NSRect rect) {
        [NSColor.blackColor setFill];
        [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:panelRadius yRadius:panelRadius] fill];
        return YES;
    }];
    mask.capInsets = NSEdgeInsetsMake(panelRadius, panelRadius, panelRadius, panelRadius);
    mask.resizingMode = NSImageResizingModeStretch;
    return mask;
}

// AppKit recycles these cells as the query changes and results scroll.
@interface ResultCell : NSView
@property NSImageView *picture;
@property NSTextField *name, *subtitle, *meta;
@end

@implementation ResultCell {
    NSArray *_shown;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.identifier = @"ResultCell";
        _picture = [[NSImageView alloc] initWithFrame:NSMakeRect(17, 8, 24, 24)];
        _picture.imageScaling = NSImageScaleProportionallyUpOrDown;
        _name = label(@"", NSZeroRect, 13, NSFontWeightMedium, NSColor.labelColor);
        _subtitle = label(@"", NSZeroRect, 12, NSFontWeightRegular, subdued());
        _meta = label(@"", NSZeroRect, 12, NSFontWeightRegular, subdued());
        _meta.alignment = NSTextAlignmentRight;
        self.subviews = @[_picture, _name, _subtitle, _meta];
    }
    return self;
}
- (void)configure:(NSArray *)row width:(CGFloat)width {
    if (NSWidth(self.frame) == width && [_shown isEqual:row]) return;
    _shown = row;
    _picture.image = icon(row[4], [row[5] unsignedIntValue]);
    _name.stringValue = row[1];
    _subtitle.stringValue = row[2];
    _subtitle.hidden = ![row[2] length];
    _meta.stringValue = row[3];
    CGFloat titleWidth = _subtitle.hidden ? width - 218 : MIN(ceil([row[1] sizeWithAttributes:@{NSFontAttributeName:_name.font}].width) + 11, 324);
    _name.frame = NSMakeRect(51, 11, titleWidth, 18);
    _subtitle.frame = NSMakeRect(51 + titleWidth, 11, width - 212 - titleWidth, 17);
    _meta.frame = NSMakeRect(width - 151, 11, 132, 17);
}
@end

@implementation Controller
- (NSTextField *)searchField:(Class)kind {
    NSTextField *field = [[kind alloc] initWithFrame:NSMakeRect(16, 432, 568, 24)];
    field.delegate = self;
    field.bordered = NO;
    field.drawsBackground = NO;
    field.focusRingType = NSFocusRingTypeNone;
    field.usesSingleLineMode = YES;
    field.font = [NSFont systemFontOfSize:17];
    field.cell.scrollable = YES;
    field.autoresizingMask = NSViewMinYMargin;
    [field setAccessibilityLabel:@"Search"];
    return field;
}
- (void)button:(id)sender { emit((uint32_t)[sender tag]); }
// logging out or an update quits without bc_close
- (void)applicationWillTerminate:(NSNotification *)note { restoreSpotlight(); }
- (void)showMenuFrom:(NSButton *)button {
    trackRow(nil);
    BOOL nativeMenu = YES;
    if (@available(macOS 26, *)) {
        if (_glass && !NSWorkspace.sharedWorkspace.voiceOverEnabled) {
            GlassMenu *popup = [[GlassMenu alloc] initWithContentRect:NSZeroRect styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
            keepColors(popup);
            [popup present:_menu from:button];
            nativeMenu = NO;
        }
    }
    if (nativeMenu) {
        // A bare Return key equivalent can override the highlighted item in AppKit.
        for (NSMenuItem *item in _menu.itemArray) {
            if ([item.keyEquivalent isEqual:@"\r"] && item.keyEquivalentModifierMask == 0) item.keyEquivalent = @"";
        }
        NSRect anchor = [button convertRect:button.bounds toView:_body];
        BOOL footer = button == _actions || button == _launcherMenu;
        NSPoint origin = NSMakePoint(button == _launcherMenu ? NSMinX(anchor) : NSMaxX(anchor) - _menu.size.width,
                                     footer ? NSMaxY(anchor) + 8 + _menu.size.height : 430);
        [_menu popUpMenuPositioningItem:nil atLocation:origin inView:_body];
    }
    _menu = nil;
    if (_window.keyWindow) focusInput();
    else if (_shown) emit(10);
}
- (void)platformMenu:(NSButton *)sender {
    _menu = [NSMenu new];
    NSArray *platforms = @[@"All Platforms", @"macOS", @"Windows"];
    for (NSUInteger i = 0; i < platforms.count; i++) {
        NSMenuItem *item = [_menu addItemWithTitle:platforms[i] action:@selector(button:) keyEquivalent:@""];
        item.target = self;
        item.tag = 37 | (i << 8);
        item.state = sender.tag == (NSInteger)i ? NSControlStateValueOn : NSControlStateValueOff;
    }
    [self showMenuFrom:sender];
}
- (void)launcherMenu:(NSButton *)sender {
    _menu = [NSMenu new];
    NSMutableArray *items = [@[@[@"New Note", @26, @"n"], @[@"Settings…", @8, @","]] mutableCopy];
    if (_updates) {
        NSString *title = _availableVersion ? [NSString stringWithFormat:@"Update to %@…", _availableVersion] : @"Check for Updates…";
        [items insertObject:@[title, @38, @""] atIndex:_availableVersion ? 0 : items.count];
    }
    [items addObject:@[@"Quit Cuebar", @11, @""]];
    for (NSArray *entry in items) {
        NSMenuItem *item = [_menu addItemWithTitle:entry[0] action:@selector(button:) keyEquivalent:entry[2]];
        item.target = self;
        item.tag = [entry[1] integerValue];
    }
    [self showMenuFrom:sender];
}
- (void)tile:(NSButton *)sender {
    emit((NSApp.currentEvent.clickCount > 1 ? 12 : 14) | ((uint32_t)sender.tag << 8));
    focusInput();
}
- (void)windowWillClose:(NSNotification *)note {
    if (note.object == _preferences) {
        emit(21 | (_preferences.destination << 8));
        dispatch_async(dispatch_get_main_queue(), ^{ if (note.object == self.preferences) self.preferences = nil; });
    }
    if (note.object == _editor && !_accepted) emit(23);
    if (note.object == _welcome && !_accepted) { leaveGuide(); emit(25); }
}
- (void)saveNote:(id)sender {
    NSData *data = [_note.string dataUsingEncoding:NSUTF8StringEncoding];
    if (![_note.string stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].length || data.length > 1048576) {
        NSAlert *alert = [NSAlert new];
        alert.messageText = data.length > 1048576 ? @"Notes can be up to 1 MB." : @"Write something to save this note.";
        [alert beginSheetModalForWindow:_editor completionHandler:nil];
        return;
    }
    _accepted = YES;
    [app.events addObject:data];
    [_editor close];
}
- (void)controlTextDidChange:(NSNotification *)note {
    if (_updating) return;
    if ([app.events.lastObject isKindOfClass:NSString.class]) [app.events removeLastObject];
    [app.events addObject:_field.stringValue.copy];
}
- (void)controlTextDidBeginEditing:(NSNotification *)note {
    if (note.object == _field) [(NSTextView *)_field.currentEditor setInsertionPointColor:NSColor.labelColor];
}
- (void)windowDidResignKey:(NSNotification *)note {
    if (note.object == _window && _shown && !_menu && !app.confirming) emit(10);
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)visible {
    if (!_shown) emit(9);
    return YES;
}
- (void)choose:(id)sender {
    NSInteger r = _table.clickedRow;
    if ((_layout != 2 || NSApp.currentEvent.clickCount >= 2) && r >= 0 && r < (NSInteger)_rows.count && [_rows[r] isKindOfClass:NSArray.class])
        emit(12 | ([_rows[r][0] unsignedIntValue] << 8));
    focusInput();
}
- (void)tableViewSelectionDidChange:(NSNotification *)note {
    NSInteger r = _table.selectedRow;
    if (!_updating && r >= 0 && r < (NSInteger)_rows.count && [_rows[r] isKindOfClass:NSArray.class])
        emit(14 | ([_rows[r][0] unsignedIntValue] << 8));
}
- (NSInteger)numberOfRowsInTableView:(NSTableView *)table { return _rows.count; }
- (BOOL)tableView:(NSTableView *)table shouldSelectRow:(NSInteger)row {
    return [_rows[row] isKindOfClass:NSArray.class];
}
- (CGFloat)tableView:(NSTableView *)table heightOfRow:(NSInteger)row {
    if ([_rows[row] isKindOfClass:NSString.class]) return 27;
    return _cards[_rows[row][0]] ? cardHeight + cardGap : _layout == 1 ? 54 : 40;
}
- (NSTableRowView *)tableView:(NSTableView *)table rowViewForRow:(NSInteger)row {
    Highlight *view = [[Highlight alloc] initWithFrame:NSZeroRect];
    view.card = [_rows[row] isKindOfClass:NSArray.class] && _cards[_rows[row][0]];
    if ([self tableView:table shouldSelectRow:row]) [view enableHover];
    return view;
}
- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column row:(NSInteger)i {
    id row = _rows[i];
    BOOL group = [row isKindOfClass:NSString.class];
    if (!group && _cards[row[0]]) return answerCard(_cards[row[0]], column.width);
    NSView *rich = group ? nil : extensionRow([row[0] unsignedIntegerValue], column.width);
    if (rich) return rich;
    if (!group && _layout == 0) {
        ResultCell *cell = [table makeViewWithIdentifier:@"ResultCell" owner:self];
        if (!cell) cell = [[ResultCell alloc] initWithFrame:NSMakeRect(0, 0, column.width, 40)];
        [cell configure:row width:column.width];
        return cell;
    }
    NSView *view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, column.width, group ? 27 : (_layout == 1 ? 54 : 40))];
    if (group) {
        NSTextField *name = label(row, NSMakeRect(17, 4, column.width - 34, 16), 12, NSFontWeightRegular, subdued());
        [view addSubview:name];
        NSString *note = sectionSubtitle(row);
        if (note.length) {
            CGFloat left = 17 + MIN(column.width - 34, ceil(name.fittingSize.width)) + 8;
            [view addSubview:label(note, NSMakeRect(left, 4, MAX(0, column.width - 17 - left), 16), 12, NSFontWeightRegular, ink(0.42))];
        }
        return view;
    }
    NSArray *r = row;
    NSImageView *pic = [NSImageView imageViewWithImage:icon(r[4], [r[5] unsignedIntValue])];
    pic.imageScaling = NSImageScaleProportionallyUpOrDown;
    pic.frame = NSMakeRect(17, _layout == 1 ? 15 : 8, 24, 24);
    [view addSubview:pic];
    NSTextField *name = label(r[1], NSZeroRect, 13, NSFontWeightMedium, NSColor.labelColor);
    if (_layout == 2) {
        name.frame = NSMakeRect(52, 11, column.width - 72, 18);
        [view addSubview:name];
        return view;
    }
    if (_layout == 1) {
        NSString *avatarPath = _avatars[r[0]];
        CGFloat right = column.width - 48;
        if (avatarPath.length) {
            NSImageView *portrait = [NSImageView imageViewWithImage:avatar(avatarPath)];
            portrait.frame = NSMakeRect(column.width - 36, 18, 17, 17);
            [view addSubview:portrait];
        }
        NSTextField *by = label(r[3], NSZeroRect, 12, NSFontWeightRegular, subdued());
        CGFloat byWidth = MIN(130, ceil([r[3] sizeWithAttributes:@{NSFontAttributeName:by.font}].width) + 8);
        by.frame = NSMakeRect(right - byWidth, 18, byWidth, 17);
        by.alignment = NSTextAlignmentRight;
        [view addSubview:by];
        right -= byWidth;
        if ([r[3] length] && [NSCharacterSet.decimalDigitCharacterSet characterIsMember:[r[3] characterAtIndex:0]]) {
            NSImageView *downloads = [NSImageView imageViewWithImage:glyph(@"arrow-down-circle", 15)];
            downloads.frame = NSMakeRect(right - 17, 19, 15, 15);
            downloads.contentTintColor = subdued();
            [view addSubview:downloads];
            right -= 19;
        }
        name.frame = NSMakeRect(51, [r[2] length] ? 27 : 18, right - 69, 18);
        [view addSubview:name];
        [view addSubview:label(r[2], NSMakeRect(51, 9, right - 69, 17), 12, NSFontWeightRegular, subdued())];
        view.toolTip = r[2];
        return view;
    }
    return view;
}
// Typing usually changes what rows say, not which rows are headings. Then the visible ones change in place,
// because rebuilding the table takes most of an update.
- (void)replaceRows:(NSMutableArray *)rows {
    static BOOL drawnPlain;
    BOOL plain = _layout == 0 && !_cards.count && !extensionIs(@"list"), kept = plain && drawnPlain && _rows.count && rows.count;
    drawnPlain = plain;
    NSArray *old = _rows;
    for (NSUInteger i = 0; kept && i < MIN(old.count, rows.count); i++)
        kept = [old[i] isKindOfClass:NSString.class] == [rows[i] isKindOfClass:NSString.class];
    _rows = rows;
    if (!kept) { [_table reloadData]; return; }
    NSIndexSet *extra = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(MIN(old.count, rows.count), MAX(old.count, rows.count) - MIN(old.count, rows.count))];
    if (rows.count > old.count) [_table insertRowsAtIndexes:extra withAnimation:NSTableViewAnimationEffectNone];
    if (rows.count < old.count) [_table removeRowsAtIndexes:extra withAnimation:NSTableViewAnimationEffectNone];
    CGFloat width = _table.tableColumns.firstObject.width;
    [_table enumerateAvailableRowViewsUsingBlock:^(NSTableRowView *view, NSInteger i) {
        if (i >= (NSInteger)rows.count) return;
        NSView *cell = view.numberOfColumns ? [view viewAtColumn:0] : nil;
        if ([cell isKindOfClass:ResultCell.class]) [(ResultCell *)cell configure:rows[i] width:width];
        else if ([rows[i] isKindOfClass:NSString.class]) [(NSTextField *)cell.subviews.firstObject setStringValue:rows[i]];
    }];
}
- (void)material:(BOOL)glass {
    glass = glass && !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency;
    if (_body.superview && _glass == glass) {
        if (!glass) [_window.appearance performAsCurrentDrawingAppearance:^{
            self.window.contentView.layer.backgroundColor = NSColor.windowBackgroundColor.CGColor;
        }];
        return;
    }
    _glass = glass;
    if (@available(macOS 26, *)) {
        for (NSButton *button in @[_back, _filter, _platform]) {
            button.bezelStyle = NSBezelStyleGlass;
            button.bordered = glass;
            button.controlSize = NSControlSizeSmall;
        }
    }
    [_contextPill useGlass:glass];
    [_actionPill useGlass:glass];
    [_body removeFromSuperview];
    NSRect bounds = NSMakeRect(0, 0, panelWidth, NSHeight(_window.frame));
    NSView *base;
    if (glass) {
        if (@available(macOS 26, *)) {
            NSGlassEffectView *surface = [[NSGlassEffectView alloc] initWithFrame:bounds];
            surface.style = NSGlassEffectViewStyleRegular;
            surface.cornerRadius = panelRadius;
            surface.contentView = _body;
            base = surface;
        } else {
            NSVisualEffectView *surface = [[NSVisualEffectView alloc] initWithFrame:bounds];
            surface.material = NSVisualEffectMaterialHUDWindow;
            surface.blendingMode = NSVisualEffectBlendingModeBehindWindow;
            surface.state = NSVisualEffectStateActive;
            surface.maskImage = panelMask();
            base = surface;
        }
    } else {
        base = [[NSView alloc] initWithFrame:bounds];
        base.wantsLayer = YES;
        [_window.appearance performAsCurrentDrawingAppearance:^{
            base.layer.backgroundColor = NSColor.windowBackgroundColor.CGColor;
        }];
    }
    if (!_body.superview) [base addSubview:_body];
    base.wantsLayer = YES;
    base.layer.cornerRadius = panelRadius;
    base.layer.cornerCurve = kCACornerCurveContinuous;
    base.layer.masksToBounds = YES;
    _window.contentView = base;
    _body.frame = bounds;
    _body.wantsLayer = YES;
    _body.layer.cornerRadius = panelRadius;
    _body.layer.cornerCurve = kCACornerCurveContinuous;
    _body.layer.masksToBounds = YES;
    _body.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    focusInput();
}
- (void)setup {
    NSRect bounds = NSMakeRect(0, 0, panelWidth, panelHeight);
    _window = [[Panel alloc] initWithContentRect:bounds styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
    keepColors(_window);
    _window.title = @"Cuebar";
    _window.delegate = self;
    _window.level = NSFloatingWindowLevel;
    _window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    _window.opaque = NO;
    _window.backgroundColor = NSColor.clearColor;
    _window.hasShadow = YES;
    _window.hidesOnDeactivate = NO;
    _window.acceptsMouseMovedEvents = YES;
    _window.releasedWhenClosed = NO;
    _window.animationBehavior = NSWindowAnimationBehaviorNone;
    _body = [[NSView alloc] initWithFrame:bounds];
    _rows = [NSMutableArray new];
    _positions = [NSMutableArray new];
    _avatars = [NSMutableDictionary new];
    _icons = [NSCache new];
    _icons.countLimit = 256;
    _field = [self searchField:NSTextField.class];
    [_body addSubview:_field];
    _back = button(@"", NSMakeRect(12, 436, 28, 28), 5);
    NSImage *arrow = [[NSImage alloc] initWithContentsOfFile:[NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"icons/arrow-left.png"]];
    arrow.size = NSMakeSize(16, 16);
    arrow.template = YES;
    _back.image = arrow ?: [NSImage imageNamed:NSImageNameGoLeftTemplate];
    _back.contentTintColor = NSColor.labelColor;
    [_back setAccessibilityLabel:@"Back"];
    _filter = button(@"", NSMakeRect(552, 433, 136, 24), 33);
    _filter.controlSize = NSControlSizeSmall;
    _cards = [NSMutableDictionary new];
    _platform = button(@"", NSMakeRect(panelWidth - 68, 436, 54, 28), 0);
    _platform.action = @selector(platformMenu:);
    _platform.hidden = YES;
    for (NSView *view in @[_back, _filter, _platform]) view.autoresizingMask = NSViewMinYMargin;
    _scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, panelWidth, listHeight)];
    underlapFooter(_scroll);
    _scroll.hasVerticalScroller = NO;
    _scroll.autohidesScrollers = YES;
    _scroll.drawsBackground = NO;
    _table = [[Results alloc] initWithFrame:_scroll.bounds];
    [_table addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingActiveAlways | NSTrackingMouseEnteredAndExited | NSTrackingInVisibleRect owner:_table userInfo:nil]];
    _table.headerView = nil;
    _table.style = NSTableViewStylePlain;
    _table.backgroundColor = NSColor.clearColor;
    _table.intercellSpacing = NSZeroSize;
    _table.focusRingType = NSFocusRingTypeNone;
    _table.allowsEmptySelection = YES;
    _table.target = self;
    _table.action = @selector(choose:);
    _table.delegate = self;
    _table.dataSource = self;
    NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:@"result"];
    column.width = panelWidth;
    [_table addTableColumn:column];
    _scroll.documentView = _table;
    [_body addSubview:_scroll];
    _preview = [[NSView alloc] initWithFrame:NSMakeRect(317, footerInset, panelWidth - 317, listHeight - footerInset)];
    [_body addSubview:_preview];
    NSBox *rule = [[NSBox alloc] initWithFrame:NSMakeRect(0, 0, 1, listHeight - footerInset)];
    rule.boxType = NSBoxSeparator;
    [_preview addSubview:rule];
    _heading = label(@"", NSMakeRect(18, 328, 397, 24), 17, NSFontWeightMedium, NSColor.labelColor);
    _info = label(@"", NSMakeRect(18, 16, 397, 18), 12, NSFontWeightRegular, NSColor.secondaryLabelColor);
    [_preview addSubview:_heading];
    [_preview addSubview:_info];
    NSScrollView *reading = [NSTextView scrollableTextView];
    reading.frame = NSMakeRect(15, 50, 406, 263);
    reading.drawsBackground = NO;
    _reading = (NSTextView *)reading.documentView;
    _reading.drawsBackground = NO;
    _reading.editable = NO;
    _reading.font = [NSFont systemFontOfSize:14];
    _reading.textColor = NSColor.labelColor;
    reading.wantsLayer = YES;
    dissolve(reading, 24);
    [_preview addSubview:reading];
    _thumbnail = [[NSImageView alloc] initWithFrame:reading.frame];
    _thumbnail.imageScaling = NSImageScaleProportionallyUpOrDown;
    [_preview addSubview:_thumbnail];
    _tiles = [[NSScrollView alloc] initWithFrame:_scroll.frame];
    underlapFooter(_tiles);
    _tiles.drawsBackground = NO;
    _tiles.hasVerticalScroller = YES;
    _tiles.autohidesScrollers = YES;
    _tiles.documentView = [[NSView alloc] initWithFrame:_tiles.bounds];
    [_body addSubview:_tiles];
    _emojiScroll = [[NSScrollView alloc] initWithFrame:_scroll.frame];
    underlapFooter(_emojiScroll);
    _emojiScroll.drawsBackground = NO;
    _emojiScroll.hasVerticalScroller = NO;
    _emoji = [[EmojiGrid alloc] initWithFrame:_emojiScroll.bounds];
    _emojiScroll.documentView = _emoji;
    _emojiScroll.hidden = YES;
    [_body addSubview:_emojiScroll];
    _detail = [NSTextView scrollableTextView];
    _detail.frame = _scroll.frame;
    underlapFooter(_detail);
    _detail.drawsBackground = NO;
    _detail.autohidesScrollers = YES;
    _text = (NSTextView *)_detail.documentView;
    _text.editable = NO;
    _text.drawsBackground = NO;
    _text.textContainerInset = NSMakeSize(15, 15);
    _text.font = [NSFont systemFontOfSize:14];
    [_body addSubview:_detail];
    _contextPill = [[FooterPill alloc] initWithFrame:NSMakeRect(pillMargin, pillMargin, pillHeight, pillHeight)];
    _actionPill = [[FooterPill alloc] initWithFrame:_contextPill.frame];
    [_body addSubview:_contextPill];
    [_body addSubview:_actionPill];
    _mark = [NSImageView new];
    _mark.frame = NSMakeRect(10, 9, 18, 18);
    [_contextPill.content addSubview:_mark];
    _status = label(@"", NSMakeRect(34, 9, 0, 17), 13, NSFontWeightMedium, subdued());
    [_contextPill.content addSubview:_status];
    _launcherMenu = footerButton(_contextPill, pillHeight, 0);
    _launcherMenu.action = @selector(launcherMenu:);
    _launcherMenu.image = glyph(@"menu", 16);
    _launcherMenu.contentTintColor = subdued();
    [_launcherMenu setAccessibilityLabel:@"Cuebar Menu"];
    _updateBadge = [[NSView alloc] initWithFrame:NSMakeRect(24, 24, 7, 7)];
    _updateBadge.wantsLayer = YES;
    _updateBadge.layer.cornerRadius = 3.5;
    _updateBadge.layer.backgroundColor = NSColor.controlAccentColor.CGColor;
    _updateBadge.hidden = YES;
    [_launcherMenu addSubview:_updateBadge];
    _primary = footerButton(_actionPill, 28, 4);
    _actions = footerButton(_actionPill, 28, 6);
    [_actions setAccessibilityLabel:@"Actions"];
}
@end

static OSStatus hot(EventHandlerCallRef call, EventRef event, void *context) {
    (void)call;
    (void)context;
    EventHotKeyID key = {0};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, NULL, sizeof(key), NULL, &key) != noErr)
        return eventNotHandledErr;
    // a shortcut being recorded in settings can't be one cuebar already listens for
    if (settingsShortcutTaken()) return noErr;
    if (key.signature == 'BcKy') emit(34 | (key.id << 8));
    else if (key.signature == 'Cueb') { if (!heardShortcut()) emit(9); }
    else return eventNotHandledErr;
    return noErr;
}

// whether macOS has an enabled shortcut of its own on these keys.
// ones with the fn key don't match, because arrow keys always report it
static BOOL reserved(unsigned short code, uint32_t mask) {
    CFArrayRef list = NULL;
    if (CopySymbolicHotKeys(&list) != noErr) return NO;
    for (NSDictionary *entry in CFBridgingRelease(list)) {
        if ([entry[(__bridge NSString *)kHISymbolicHotKeyEnabled] boolValue] &&
            [entry[(__bridge NSString *)kHISymbolicHotKeyCode] unsignedIntValue] == code &&
            [entry[(__bridge NSString *)kHISymbolicHotKeyModifiers] unsignedIntValue] == mask) return YES;
    }
    return NO;
}

uint32_t bc_bind(uint32_t slot, uint32_t mods, uint32_t key) {
    if (!keyHandler || slot == 0 || slot > 256) return 0;
    if (customKeys[slot]) {
        UnregisterEventHotKey(customKeys[slot]);
        customKeys[slot] = NULL;
    }
    if (!key) return 1;
    static const unsigned short codes[] = {0,11,8,2,14,3,5,4,34,38,40,37,46,45,31,35,12,15,1,17,32,9,13,7,16,6,29,18,19,20,21,23,22,26,28,25};
    if (!(mods & 11)) return 0;
    uint32_t mask = ((mods & 1) ? controlKey : 0) | ((mods & 2) ? optionKey : 0) | ((mods & 4) ? shiftKey : 0) | ((mods & 8) ? cmdKey : 0);
    unsigned short code;
    switch (key) {
        case NSLeftArrowFunctionKey: code = kVK_LeftArrow; break;
        case NSRightArrowFunctionKey: code = kVK_RightArrow; break;
        case NSDownArrowFunctionKey: code = kVK_DownArrow; break;
        case NSUpArrowFunctionKey: code = kVK_UpArrow; break;
        case ' ': code = kVK_Space; break;
        default:
            if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
                code = codes[key >= 'A' ? key - 'A' : key - '0' + 26];
                break;
            }
            NSInteger typed = keyCodeTyping(currentLayout(), key);
            if (typed < 0) return 0;
            code = typed;
    }
    if (RegisterEventHotKey(code, mask, (EventHotKeyID){'BcKy', slot}, GetApplicationEventTarget(), 0, &customKeys[slot]) != noErr) return 0;
    return reserved(code, mask) ? 2 : 1;
}

static FSEventStreamRef applicationChanges;

static void appsChanged(ConstFSEventStreamRef stream, void *context, size_t count, void *paths,
                        const FSEventStreamEventFlags *flags, const FSEventStreamEventId *ids) {
    if (!app || stream != applicationChanges) return;
    for (size_t i = 0; i < count; ++i) {
        // Ignore churn inside bundles. Installs and removals also change the parent directory.
        if (strstr(((char **)paths)[i], ".app/") && !(flags[i] & kFSEventStreamEventFlagMustScanSubDirs)) continue;
        if ([app.events.lastObject isEqual:@40]) return;
        emit(40);
        // Interrupt nextEventMatchingMask even during the hidden panel's long idle wait.
        [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint
            modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
        return;
    }
}

static void watchApplications(void) {
    NSString *home = NSProcessInfo.processInfo.environment[@"HOME"] ?: NSHomeDirectory();
    NSArray *folders = @[[home stringByAppendingPathComponent:@"Applications"], @"/Applications",
                         @"/System/Applications", @"/System/Library/CoreServices/Applications"];
    applicationChanges = FSEventStreamCreate(NULL, appsChanged, NULL, (__bridge CFArrayRef)folders,
                                             kFSEventStreamEventIdSinceNow, 0.3, kFSEventStreamCreateFlagWatchRoot);
    if (!applicationChanges) return;
    FSEventStreamSetDispatchQueue(applicationChanges, dispatch_get_main_queue());
    if (!FSEventStreamStart(applicationChanges)) {
        FSEventStreamInvalidate(applicationChanges);
        FSEventStreamRelease(applicationChanges);
        applicationChanges = NULL;
    }
}

// spotlight's own shortcut in system settings
static const uint32_t spotlightHotKey = 64;
// set while cuebar keeps spotlight's shortcut off, so it only gives back what it took
static NSString *const spotlightRestore = @"RestoreSpotlightShortcut";
static const uint32_t spotlightKey = 1u << 22;

// SkyLight changes the running session, the preference file keeps it after logging out
static void *skyLight(const char *name) {
    static void *library;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ library = dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight", RTLD_LAZY); });
    void *found = library ? dlsym(library, name) : NULL;
    return found ?: dlsym(RTLD_DEFAULT, name);
}

static BOOL spotlightEnabled(void) {
    bool (*enabled)(uint32_t) = skyLight("SLSIsSymbolicHotKeyEnabled") ?: skyLight("CGSIsSymbolicHotKeyEnabled");
    if (enabled) return enabled(spotlightHotKey);
    NSDictionary *keys = CFBridgingRelease(CFPreferencesCopyAppValue(CFSTR("AppleSymbolicHotKeys"), CFSTR("com.apple.symbolichotkeys")));
    NSDictionary *entry = [keys isKindOfClass:NSDictionary.class] ? keys[@"64"] : nil;
    return ![entry isKindOfClass:NSDictionary.class] || ![entry[@"enabled"] isEqual:@NO];
}

static BOOL switchSpotlight(BOOL on) {
    CFStringRef domain = CFSTR("com.apple.symbolichotkeys"), name = CFSTR("AppleSymbolicHotKeys");
    NSDictionary *saved = CFBridgingRelease(CFPreferencesCopyAppValue(name, domain));
    NSMutableDictionary *keys = [saved isKindOfClass:NSDictionary.class] ? [saved mutableCopy] : [NSMutableDictionary new];
    NSDictionary *old = keys[@"64"];
    NSMutableDictionary *entry = [old isKindOfClass:NSDictionary.class] ? [old mutableCopy] :
        [@{@"value": @{@"parameters": @[@32, @(kVK_Space), @(NSEventModifierFlagCommand)], @"type": @"standard"}} mutableCopy];
    entry[@"enabled"] = @(on);
    keys[@"64"] = entry;
    CFPreferencesSetAppValue(name, (__bridge CFDictionaryRef)keys, domain);
    BOOL kept = CFPreferencesAppSynchronize(domain);
    CGError (*live)(uint32_t, bool) = skyLight("SLSSetSymbolicHotKeyEnabled") ?: skyLight("CGSSetSymbolicHotKeyEnabled");
    BOOL applied = live && live(spotlightHotKey, on) == kCGErrorSuccess;
    return kept || applied;
}

// give ⌘ space back to spotlight when cuebar took it
static void restoreSpotlight(void) {
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    if (![defaults boolForKey:spotlightRestore]) return;
    switchSpotlight(YES);
    [defaults removeObjectForKey:spotlightRestore];
}

// turn spotlight's shortcut off and say whether ⌘ space is free
static BOOL takeSpotlight(void) {
    if (!spotlightEnabled()) return YES;
    if (!switchSpotlight(NO)) return NO;
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:spotlightRestore];
    return YES;
}

// register the shortcut that opens the launcher
// ⌘ space replaces spotlight's, otherwise ⌥ space or ⌃ ⌥ space when that's taken
static uint32_t chooseLaunchKey(BOOL spotlight) {
    if (hotKey) UnregisterEventHotKey(hotKey);
    hotKey = NULL;
    EventHotKeyID id = { 'Cueb', 1 };
    EventTargetRef target = GetApplicationEventTarget();
    if (spotlight && takeSpotlight() && RegisterEventHotKey(kVK_Space, cmdKey, id, target, 0, &hotKey) == noErr)
        return 2 | spotlightKey;
    restoreSpotlight();
    if (RegisterEventHotKey(kVK_Space, optionKey, id, target, 0, &hotKey) == noErr) return 2;
    if (RegisterEventHotKey(kVK_Space, optionKey | controlKey, id, target, 0, &hotKey) == noErr) return 10;
    return 0;
}

static uint32_t currentKeys;

static uint32_t registerLaunchKey(BOOL spotlight) { return currentKeys = chooseLaunchKey(spotlight); }

uint32_t launchKeys(void) { return currentKeys; }

uint32_t bc_launch_key(uint32_t spotlight) {
    @autoreleasepool {
        if (!keyHandler) return 0;
        uint32_t keys = registerLaunchKey(spotlight != 0);
        settingsKeysChanged(keys);
        return keys;
    }
}

uint32_t bc_open(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        app = [Controller new];
        app.events = [NSMutableArray new];
        NSApp.delegate = app;
        [NSApp finishLaunching];
        [app setup];
        watchApplications();
        watchPermissions();
        EventTypeSpec type = { kEventClassKeyboard, kEventHotKeyPressed };
        app.updates = startUpdater();
        uint32_t updates = app.updates ? 128 : 0;
        if (InstallApplicationEventHandler(hot, 1, &type, NULL, &keyHandler) != noErr) return 5 | updates;
        // spotlight keeps ⌘ space until the settings ask for it. 16 offers pasting, and bc_paste says when macOS blocks it
        return 5 | registerLaunchKey(NO) | 16 | updates;
    }
}

NSScreen *pointerScreen(void) {
    for (NSScreen *screen in NSScreen.screens)
        if (NSPointInRect(NSEvent.mouseLocation, screen.frame)) return screen;
    return NSScreen.mainScreen;
}

void bc_show(uint32_t visible) {
    @autoreleasepool {
        app.shown = visible;
        Panel *window = app.window;
        if (!visible) {
            app.targets = nil;
            showSkeleton(NO);
            if (reduceMotion() || !window.visible) { [window orderOut:nil]; return; }
            window.ignoresMouseEvents = YES;
            [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
                context.duration = 0.1;
                context.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
                window.animator.alphaValue = 0;
            } completionHandler:^{
                if (!app.shown) [window orderOut:nil];
            }];
            return;
        }
        window.ignoresMouseEvents = NO;
        window.alphaValue = 1;
        NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
        app.previous = front.processIdentifier == NSProcessInfo.processInfo.processIdentifier ? nil : front;
        NSRect area = pointerScreen().visibleFrame;
        CGFloat top = NSMinY(area) + (area.size.height - panelHeight) * 0.62 + panelHeight;
        [app.window setFrameTopLeftPoint:NSMakePoint(round(NSMidX(area) - panelWidth / 2), round(top))];
        placeToast();
        [app.window orderFrontRegardless];
        [app.window makeKeyWindow];
        focusInput();
        arrive(window.contentView, 0, -7, 0.19);
    }
}

void bc_recording(uint32_t on) { app.recording = on != 0; }

void bc_tidy(void) {
    @autoreleasepool {
        if (app.shown) return;
        app.rows = [NSMutableArray new];
        [app.positions removeAllObjects];
        [app.avatars removeAllObjects];
        [app.cards removeAllObjects];
        app.reading.string = @"";
        app.text.string = @"";
        [app.table reloadData];
        app.tiles.documentView.subviews = @[];
        app.thumbnail.image = nil;
        [app.emoji load:[NSData data]];
        [app.icons removeAllObjects];
        // The window server holds on to the bitmaps of a hidden window until it's on screen again,
        // so put it there unseen for a moment.
        Panel *window = app.window;
        if (!window.visible) {
            window.alphaValue = 0;
            window.ignoresMouseEvents = YES;
            [window orderBack:nil];
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
                if (!app.shown) [window orderOut:nil];
            });
        }
    }
    malloc_zone_pressure_relief(NULL, 0);
}

void bc_close(void) {
    @autoreleasepool {
        if (applicationChanges) {
            FSEventStreamStop(applicationChanges);
            FSEventStreamInvalidate(applicationChanges);
            FSEventStreamRelease(applicationChanges);
            applicationChanges = NULL;
        }
        stopSnippets();
        if (hotKey) UnregisterEventHotKey(hotKey);
        hotKey = NULL;
        restoreSpotlight();
        for (uint32_t slot = 1; slot <= 256; slot++) bc_bind(slot, 0, 0);
        if (keyHandler) RemoveEventHandler(keyHandler);
        closePermissionGuide();
        [app.preferences close];
        [app.welcome close];
        [app.editor close];
        [app.window close];
        NSApp.delegate = nil;
        app = nil;
    }
}

uint32_t bc_poll(uint32_t wait, uint8_t *text, size_t cap) {
    @autoreleasepool {
        NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:wait / 1000.0];
        while (!app.events.count) {
            NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:deadline inMode:NSDefaultRunLoopMode dequeue:YES];
            if (!e) break;
            [NSApp sendEvent:e];
            [NSApp updateWindows];
            if (deadline.timeIntervalSinceNow <= 0) break;
        }
        if (!app.events.count) return 0;
        id entry = app.events.firstObject;
        [app.events removeObjectAtIndex:0];
        if ([entry isKindOfClass:NSNumber.class]) return [entry unsignedIntValue];
        uint32_t kind = 1;
        if ([entry isKindOfClass:NSArray.class]) {
            kind = [entry[0] unsignedIntValue];
            entry = entry[1];
        } else if ([entry isKindOfClass:NSData.class]) kind = 22;
        NSData *data = kind == 22 ? entry : [entry dataUsingEncoding:NSUTF8StringEncoding];
        if (data.length > cap) { NSBeep(); return 0; }
        [data getBytes:text length:data.length];
        return kind | (uint32_t)(data.length << 8);
    }
}
