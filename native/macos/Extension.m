#import "Launcher.h"
#import "ShortcutKey.h"

static const CGFloat splitWidth = 300, sideWidth = 240, paneInset = 16;

@interface FlippedView : NSView
@end
@implementation FlippedView
- (BOOL)isFlipped { return YES; }
@end

static NSData *viewData;
static NSDictionary *view;
static NSUInteger selectedItem;
static NSInteger requestedMore;

static NSString *kind(void) { return view[@"kind"]; }
static NSArray *items(void) { return view[@"items"]; }
BOOL extensionIs(NSString *name) { return [kind() isEqual:name]; }

void bc_view(const uint8_t *data, size_t len) {
    @autoreleasepool {
        NSData *next = len ? [NSData dataWithBytes:data length:len] : nil;
        if (next == viewData || [next isEqual:viewData]) return;
        NSDictionary *old = view;
        viewData = next;
        view = next ? [NSJSONSerialization JSONObjectWithData:next options:0 error:nil] : nil;
        if (![view isKindOfClass:NSDictionary.class]) view = nil;
        if ([old[@"items"] count] != [view[@"items"] count]) requestedMore = -1;
    }
}

// Actions of whatever the action menu and shortcuts apply to.
NSArray<NSDictionary *> *extensionActions(void) {
    if (selectedItem < items().count) return items()[selectedItem][@"actions"];
    return view[@"actions"];
}
NSDictionary *extensionChoice(NSUInteger index) {
    NSArray *choices = view[@"choices"];
    return index < choices.count ? choices[index][@"image"] : nil;
}

static NSEventModifierFlags modifiers(NSArray<NSString *> *names) {
    NSEventModifierFlags flags = 0;
    if ([names containsObject:@"cmd"]) flags |= NSEventModifierFlagCommand;
    if ([names containsObject:@"ctrl"]) flags |= NSEventModifierFlagControl;
    if ([names containsObject:@"opt"] || [names containsObject:@"alt"]) flags |= NSEventModifierFlagOption;
    if ([names containsObject:@"shift"]) flags |= NSEventModifierFlagShift;
    return flags;
}
static NSString *keyText(NSString *name) {
    NSDictionary *names = @{
        @"return":@"\r", @"enter":@"\r", @"delete":@"\b", @"backspace":@"\b", @"deleteForward":@"\x7f", @"tab":@"\t", @"space":@" ", @"escape":@"\x1b",
        @"arrowUp":@"\uF700", @"arrowDown":@"\uF701", @"arrowLeft":@"\uF702", @"arrowRight":@"\uF703",
        @"home":@"\uF729", @"end":@"\uF72B", @"pageUp":@"\uF72C", @"pageDown":@"\uF72D"
    };
    return names[name] ?: name.lowercaseString;
}

void describeAction(NSMenuItem *item, NSDictionary *action) {
    NSDictionary *shortcut = action[@"shortcut"];
    if (shortcut && !item.keyEquivalent.length) {
        item.keyEquivalent = keyText(shortcut[@"key"]);
        item.keyEquivalentModifierMask = modifiers(shortcut[@"modifiers"]);
    }
    item.representedObject = action;
    if (action[@"destructive"]) item.attributedTitle = [[NSAttributedString alloc] initWithString:item.title attributes:@{
        NSForegroundColorAttributeName:NSColor.systemRedColor, NSFontAttributeName:[NSFont menuFontOfSize:0]}];
    if (action[@"image"]) describeImage(item, action[@"image"], action[@"destructive"] ? NSColor.systemRedColor : nil);
}

void describeImage(NSMenuItem *item, NSDictionary *image, NSColor *color) {
    NSColor *tint = color ?: viewColor(image[@"tint"]);
    loadPicture(image, 16, ^(NSImage *picture) {
        NSImage *copy = tint ? tinted(picture, tint) : picture.copy;
        if (isSymbol(image) && !tint) copy.template = YES;
        else if (copy.size.width > 0) copy.size = NSMakeSize(16, 16 * copy.size.height / copy.size.width);
        item.image = copy;
    });
}

BOOL extensionShortcut(NSEvent *event) {
    if (!view) return NO;
    NSEventModifierFlags held = shortcutModifiers(event);
    if (!(held & ~NSEventModifierFlagShift)) return NO;
    NSString *plain = shortcutKey(event);
    NSArray<NSString *> *keys = shortcutKeys(event);
    if (held == NSEventModifierFlagCommand && [@[@"k", @"q", @"w", @"x", @"v", @"a", @"z"] containsObject:plain]) return NO;
    if (held == NSEventModifierFlagCommand && [plain isEqual:@"c"] && [app.window.firstResponder isKindOfClass:NSTextView.class] &&
        [(NSTextView *)app.window.firstResponder selectedRange].length) return NO;
    if ([plain isEqual:@"\x7f"] && event.keyCode == kVK_Delete) keys = @[@"\b"];
    NSArray *actions = extensionActions();
    for (NSUInteger i = 0; i < actions.count; i++) {
        NSDictionary *shortcut = actions[i][@"shortcut"];
        if (!shortcut || modifiers(shortcut[@"modifiers"]) != held) continue;
        if (![keys containsObject:keyText(shortcut[@"key"])]) continue;
        emit((uint32_t)(13 | (i << 8)));
        return YES;
    }
    return NO;
}

static NSView *chip(NSString *text, NSColor *color, NSDictionary *image) {
    NSColor *base = color ?: NSColor.labelColor;
    NSTextField *line = label(text, NSZeroRect, 12, NSFontWeightMedium, color ?: subdued());
    CGFloat width = MIN(200, ceil(line.fittingSize.width)), left = image ? 24 : 7;
    NSView *tag = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, left + width + 7, 20)];
    tag.wantsLayer = YES;
    tag.layer.cornerRadius = 6;
    [app.window.appearance performAsCurrentDrawingAppearance:^{ tag.layer.backgroundColor = [base colorWithAlphaComponent:color ? 0.16 : 0.08].CGColor; }];
    if (image) [tag addSubview:pictureView(image, NSMakeRect(6, 3, 14, 14), color ?: subdued())];
    line.frame = NSMakeRect(left, 2, width, 16);
    [tag addSubview:line];
    return tag;
}

static CGFloat placeAccessories(NSView *cell, NSArray *accessories, CGFloat right, CGFloat floorX) {
    for (NSDictionary *entry in accessories.reverseObjectEnumerator) {
        NSString *text = entry[@"text"];
        NSColor *color = viewColor(entry[@"color"]);
        NSView *piece;
        if (entry[@"tag"]) piece = chip(text, color, entry[@"image"]);
        else {
            CGFloat left = entry[@"image"] ? 20 : 0, width = 0;
            piece = [[NSView alloc] initWithFrame:NSZeroRect];
            if (text.length) {
                NSTextField *line = label(text, NSZeroRect, 12, NSFontWeightRegular, color ?: subdued());
                width = MIN(220, ceil(line.fittingSize.width));
                line.frame = NSMakeRect(left, 2, width, 16);
                [piece addSubview:line];
            } else if (left) left = 16;
            if (entry[@"image"]) [piece addSubview:pictureView(entry[@"image"], NSMakeRect(0, 2, 16, 16), subdued())];
            piece.frame = NSMakeRect(0, 0, left + width, 20);
        }
        CGFloat x = right - NSWidth(piece.frame);
        if (x < floorX) break;
        piece.frame = NSMakeRect(x, 10, NSWidth(piece.frame), 20);
        piece.toolTip = entry[@"tooltip"];
        [cell addSubview:piece];
        right = x - 10;
    }
    return right;
}

NSView *extensionRow(NSUInteger index, CGFloat width) {
    if (![kind() isEqual:@"list"] || index >= items().count) return nil;
    NSDictionary *item = items()[index];
    NSView *cell = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, width, 40)];
    CGFloat left = 17;
    if (item[@"image"]) {
        [cell addSubview:pictureView(item[@"image"], NSMakeRect(18, 9, 22, 22), NSColor.labelColor)];
        left = 51;
    }
    NSTextField *title = label(item[@"title"], NSZeroRect, 13, NSFontWeightMedium, NSColor.labelColor);
    CGFloat wanted = ceil(title.fittingSize.width), right = placeAccessories(cell, item[@"accessories"], width - 19, left + MIN(wanted, width * 0.45) + 12);
    CGFloat titleWidth = MAX(0, MIN(wanted, right - left));
    title.frame = NSMakeRect(left, 11, titleWidth, 18);
    title.toolTip = item[@"tooltip"];
    [cell addSubview:title];
    CGFloat at = left + titleWidth + 9;
    if ([item[@"subtitle"] length] && right - at > 24) {
        NSTextField *subtitle = label(item[@"subtitle"], NSMakeRect(at, 11, right - at, 17), 12, NSFontWeightRegular, subdued());
        [cell addSubview:subtitle];
    }
    return cell;
}

NSString *sectionSubtitle(NSString *title) {
    for (NSDictionary *section in view[@"sections"]) if ([section[@"title"] isEqual:title]) return section[@"subtitle"];
    return nil;
}

@interface LinkButton : NSButton
@property NSString *target_;
@end
@implementation LinkButton
- (void)follow:(id)sender { openLink(_target_); }
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:NSCursor.pointingHandCursor]; }
@end

static NSView *metadataValue(NSDictionary *entry, CGFloat room, BOOL trailing) {
    if ([entry[@"type"] isEqual:@"tags"]) {
        NSView *box = [[FlippedView alloc] initWithFrame:NSZeroRect];
        CGFloat x = 0, y = 0, widest = 0;
        for (NSDictionary *tag in entry[@"tags"]) {
            NSView *piece = chip(tag[@"text"], viewColor(tag[@"color"]), tag[@"image"]);
            CGFloat width = MIN(room, NSWidth(piece.frame));
            if (x && x + width > room) { x = 0; y += 25; }
            piece.frame = NSMakeRect(x, y, width, 20);
            [box addSubview:piece];
            x += width + 5;
            widest = MAX(widest, x - 5);
        }
        box.frame = NSMakeRect(0, 0, widest, y + 20);
        return box;
    }
    if ([entry[@"type"] isEqual:@"link"]) {
        LinkButton *button = [LinkButton buttonWithTitle:@"" target:nil action:@selector(follow:)];
        button.target = button;
        button.target_ = entry[@"target"];
        button.bordered = NO;
        button.attributedTitle = [[NSAttributedString alloc] initWithString:[entry[@"text"] stringByAppendingString:@" ↗"] attributes:@{
            NSFontAttributeName:[NSFont systemFontOfSize:12.5], NSForegroundColorAttributeName:NSColor.linkColor}];
        button.lineBreakMode = NSLineBreakByTruncatingTail;
        button.toolTip = entry[@"target"];
        button.frame = NSMakeRect(0, 0, MIN(room, ceil(button.attributedTitle.size.width) + 4), 18);
        return button;
    }
    NSView *box = [[FlippedView alloc] initWithFrame:NSZeroRect];
    CGFloat left = entry[@"image"] ? 21 : 0;
    if (left) [box addSubview:pictureView(entry[@"image"], NSMakeRect(0, 1, 16, 16), subdued())];
    NSTextField *line = [NSTextField wrappingLabelWithString:entry[@"text"]];
    line.font = [NSFont systemFontOfSize:12.5];
    line.textColor = viewColor(entry[@"color"]) ?: NSColor.labelColor;
    line.maximumNumberOfLines = 6;
    line.cell.truncatesLastVisibleLine = YES;
    line.alignment = trailing ? NSTextAlignmentRight : NSTextAlignmentLeft;
    NSSize size = [line.cell cellSizeForBounds:NSMakeRect(0, 0, room - left, 200)];
    line.frame = NSMakeRect(left, 0, MIN(room - left, ceil(size.width) + 1), MAX(18, ceil(size.height)));
    [box addSubview:line];
    box.frame = NSMakeRect(0, 0, left + ([entry[@"text"] length] ? NSWidth(line.frame) : -5), NSHeight(line.frame));
    return box;
}

static NSView *metadataView(NSArray *entries, CGFloat width, BOOL stacked) {
    FlippedView *box = [[FlippedView alloc] initWithFrame:NSMakeRect(0, 0, width, 0)];
    CGFloat y = 0;
    for (NSDictionary *entry in entries) {
        if ([entry[@"type"] isEqual:@"separator"]) {
            NSBox *rule = [[NSBox alloc] initWithFrame:NSMakeRect(0, y + 5, width, 1)];
            rule.boxType = NSBoxSeparator;
            [box addSubview:rule];
            y += 14;
            continue;
        }
        NSTextField *title = label(entry[@"title"], NSZeroRect, 12, NSFontWeightRegular, subdued());
        CGFloat name = stacked ? width : MIN(width * 0.45, ceil(title.fittingSize.width));
        NSView *value = metadataValue(entry, stacked ? width : width - name - 16, !stacked);
        title.frame = NSMakeRect(0, y, name, 16);
        value.frame = NSMakeRect(stacked ? 0 : width - NSWidth(value.frame), y + (stacked ? 19 : -1), NSWidth(value.frame), NSHeight(value.frame));
        [box addSubview:title];
        [box addSubview:value];
        y = NSMaxY(value.frame) + (stacked ? 12 : 9);
    }
    [box setFrameSize:NSMakeSize(width, y)];
    return box;
}

// Markdown with its metadata underneath, or in a column of its own on a full page.
@interface DetailPane : NSView
@end
@implementation DetailPane {
    NSScrollView *_scroll, *_side;
    NSDictionary *_shown;
    MarkdownView *_text;
    NSView *_facts;
    NSBox *_rule;
}
static NSScrollView *pageScroll(void) {
    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    scroll.drawsBackground = NO;
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.scrollerStyle = NSScrollerStyleOverlay;
    scroll.wantsLayer = YES;
    scroll.automaticallyAdjustsContentInsets = NO;
    scroll.contentInsets = NSEdgeInsetsMake(0, 0, footerInset, 0);
    scroll.documentView = [[FlippedView alloc] initWithFrame:NSZeroRect];
    return scroll;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _scroll = pageScroll();
        _side = pageScroll();
        _rule = [NSBox new];
        _rule.boxType = NSBoxSeparator;
        self.subviews = @[_scroll, _side, _rule];
    }
    return self;
}
- (void)arrange {
    CGFloat width = NSWidth(_scroll.frame), y = 12;
    if (_text) {
        CGFloat height = _text.contentHeight;
        _text.frame = NSMakeRect(paneInset, y, _text.textContainer.size.width, height);
        if (height) y += height + 14;
    }
    if (_facts && _facts.superview == _scroll.documentView) {
        [_facts setFrameOrigin:NSMakePoint(paneInset, y)];
        y += NSHeight(_facts.frame);
    }
    _scroll.documentView.frame = NSMakeRect(0, 0, width, MAX(y + 8, NSHeight(_scroll.frame) - footerInset));
}
- (void)show:(NSDictionary *)detail split:(BOOL)split {
    if (_shown == detail || [_shown isEqual:detail]) return;
    BOOL same = _shown != nil && [_shown[@"markdown"] isEqual:detail[@"markdown"]];
    BOOL live = detail[@"page"] && [_shown[@"page"] isEqual:detail[@"page"]];
    _shown = detail;
    NSArray *metadata = detail[@"metadata"];
    BOOL beside = !split && metadata.count;
    CGFloat width = NSWidth(self.bounds), side = beside ? sideWidth : 0;
    _scroll.frame = NSMakeRect(0, 0, width - side, NSHeight(self.bounds));
    _side.frame = NSMakeRect(width - side, 0, side, NSHeight(self.bounds));
    _side.hidden = !beside;
    _rule.hidden = !split && !beside;
    _rule.frame = NSMakeRect(split ? 0 : width - side, footerInset, 1, NSHeight(self.bounds) - footerInset);
    NSPoint at = _scroll.contentView.bounds.origin;
    CGFloat room = NSWidth(_scroll.frame) - 2 * paneInset;
    if (!same || !_text || _text.textContainer.size.width != room) {
        MarkdownView *previous = live ? _text : nil;
        _text = [MarkdownView viewWithWidth:room];
        __weak DetailPane *weak = self;
        _text.resized = ^{ [weak arrange]; };
        [_text show:detail[@"markdown"] after:previous];
    }
    _facts = metadata.count ? metadataView(metadata, beside ? side - 2 * paneInset : room, beside) : nil;
    _scroll.documentView.subviews = _facts && !beside ? @[_text, _facts] : @[_text];
    if (beside) {
        [_facts setFrameOrigin:NSMakePoint(paneInset, 14)];
        _side.documentView.frame = NSMakeRect(0, 0, side, NSHeight(_facts.frame) + 24);
        _side.documentView.subviews = @[_facts];
    }
    [self arrange];
    if (same || live) {
        CGFloat limit = MAX(0, NSHeight(_scroll.documentView.frame) - NSHeight(_scroll.contentView.bounds) + footerInset);
        [_scroll.contentView scrollToPoint:NSMakePoint(0, MIN(limit, at.y))];
        [_scroll reflectScrolledClipView:_scroll.contentView];
    } else [_scroll.documentView scrollPoint:NSZeroPoint];
    for (NSScrollView *scroll in @[_scroll, _side]) if (NSWidth(scroll.frame)) dissolve(scroll, footerInset + 8);
}
- (void)scrollBy:(CGFloat)distance {
    NSClipView *clip = _scroll.contentView;
    CGFloat limit = MAX(0, NSHeight(_scroll.documentView.frame) - NSHeight(clip.bounds) + footerInset);
    [clip scrollToPoint:NSMakePoint(0, MIN(limit, MAX(0, clip.bounds.origin.y + distance)))];
    [_scroll reflectScrolledClipView:clip];
}
@end

@interface EmptyPane : NSView
@end
@implementation EmptyPane
- (void)show:(NSDictionary *)empty {
    self.subviews = @[];
    CGFloat width = NSWidth(self.bounds), y = NSMidY(self.bounds) + (empty[@"image"] ? 4 : 24) + footerInset / 2;
    if (empty[@"image"]) [self addSubview:pictureView(empty[@"image"], NSMakeRect(width / 2 - 28, y + 10, 56, 56), subdued())];
    NSTextField *title = label(empty[@"title"], NSMakeRect(40, y - 22, width - 80, 20), 15, NSFontWeightMedium, NSColor.labelColor);
    title.alignment = NSTextAlignmentCenter;
    [self addSubview:title];
    NSTextField *text = [NSTextField wrappingLabelWithString:empty[@"text"] ?: @""];
    text.font = [NSFont systemFontOfSize:13];
    text.textColor = subdued();
    text.alignment = NSTextAlignmentCenter;
    text.frame = NSMakeRect(width / 2 - 200, y - 26 - 64, 400, 60);
    [self addSubview:text];
}
@end

@interface Tile : NSCollectionViewItem
@property NSView *plate, *picture;
@property NSTextField *name, *note;
@end
@implementation Tile
- (void)loadView {
    self.view = [[FlippedView alloc] initWithFrame:NSZeroRect];
    _plate = [NSView new];
    _plate.wantsLayer = YES;
    _plate.layer.cornerRadius = 10;
    _plate.layer.cornerCurve = kCACornerCurveContinuous;
    _plate.layer.masksToBounds = YES;
    _picture = [NSView new];
    _picture.wantsLayer = YES;
    [_plate addSubview:_picture];
    _name = label(@"", NSZeroRect, 12, NSFontWeightMedium, NSColor.labelColor);
    _note = label(@"", NSZeroRect, 11, NSFontWeightRegular, subdued());
    self.view.subviews = @[_plate, _name, _note];
}
- (void)prepareForReuse {
    [super prepareForReuse];
    _picture.layer.contents = nil;
    _picture.identifier = nil;
    self.selected = NO;
}
- (void)setSelected:(BOOL)selected {
    [super setSelected:selected];
    [app.window.appearance performAsCurrentDrawingAppearance:^{
        self.plate.layer.borderWidth = selected ? 2 : 0;
        self.plate.layer.borderColor = NSColor.labelColor.CGColor;
    }];
}
@end

@interface TileHeader : NSView <NSCollectionViewElement>
@property NSTextField *line;
@end
@implementation TileHeader
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _line = label(@"", NSZeroRect, 12, NSFontWeightRegular, subdued());
        [self addSubview:_line];
    }
    return self;
}
- (void)layout { [super layout]; _line.frame = NSMakeRect(17, 4, NSWidth(self.bounds) - 34, 16); }
@end

@interface TileGrid : NSCollectionView
@end

// Kept apart from the grid, which forwards delegate calls to its delegate.
@interface TileSource : NSObject <NSCollectionViewDataSource, NSCollectionViewDelegateFlowLayout>
@property(weak) TileGrid *grid;
@property NSArray<NSArray<NSNumber *> *> *groups;
@end
static TileSource *tileSource;

@implementation TileSource
- (NSDictionary *)style:(NSInteger)section {
    NSMutableDictionary *style = [view[@"tile"] mutableCopy] ?: [NSMutableDictionary new];
    [style addEntriesFromDictionary:view[@"sections"][section]];
    return style;
}
- (void)load {
    NSMutableArray *groups = [NSMutableArray new];
    for (NSUInteger i = 0; i < [view[@"sections"] count]; i++) [groups addObject:[NSMutableArray new]];
    for (NSUInteger i = 0; i < items().count; i++) [groups[[items()[i][@"section"] unsignedIntegerValue]] addObject:@(i)];
    _groups = groups;
    [_grid reloadData];
}
- (NSInteger)numberOfSectionsInCollectionView:(NSCollectionView *)grid { return _groups.count; }
- (NSInteger)collectionView:(NSCollectionView *)grid numberOfItemsInSection:(NSInteger)section { return _groups[section].count; }
- (NSSize)collectionView:(NSCollectionView *)grid layout:(NSCollectionViewLayout *)layout sizeForItemAtIndexPath:(NSIndexPath *)path {
    NSDictionary *style = [self style:path.section];
    NSInteger columns = MAX(1, [style[@"columns"] integerValue]);
    CGFloat width = floor((panelWidth - 34 - 10 * (columns - 1)) / columns), aspect = [style[@"aspect"] doubleValue] ?: 1;
    BOOL named = NO, noted = NO;
    for (NSNumber *index in _groups[path.section]) {
        NSDictionary *item = items()[index.unsignedIntegerValue];
        named |= [item[@"title"] length] > 0;
        noted |= [item[@"subtitle"] length] > 0;
        if (named && noted) break;
    }
    return NSMakeSize(width, round(width / aspect) + (named ? 22 : 0) + (noted ? 16 : 0));
}
- (NSSize)collectionView:(NSCollectionView *)grid layout:(NSCollectionViewLayout *)layout referenceSizeForHeaderInSection:(NSInteger)section {
    return NSMakeSize(panelWidth, [view[@"sections"][section][@"title"] length] ? 27 : 0);
}
- (NSView *)collectionView:(NSCollectionView *)grid viewForSupplementaryElementOfKind:(NSString *)part atIndexPath:(NSIndexPath *)path {
    TileHeader *header = [grid makeSupplementaryViewOfKind:part withIdentifier:@"TileHeader" forIndexPath:path];
    NSDictionary *section = view[@"sections"][path.section];
    NSString *subtitle = section[@"subtitle"];
    header.line.stringValue = subtitle.length ? [NSString stringWithFormat:@"%@  %@", section[@"title"], subtitle] : section[@"title"];
    return header;
}
- (NSCollectionViewItem *)collectionView:(NSCollectionView *)grid itemForRepresentedObjectAtIndexPath:(NSIndexPath *)path {
    Tile *tile = [grid makeItemWithIdentifier:@"Tile" forIndexPath:path];
    NSUInteger index = _groups[path.section][path.item].unsignedIntegerValue;
    NSDictionary *item = items()[index], *style = [self style:path.section], *image = item[@"image"];
    NSSize size = [self collectionView:grid layout:grid.collectionViewLayout sizeForItemAtIndexPath:path];
    CGFloat tall = round(size.width / ([style[@"aspect"] doubleValue] ?: 1));
    tile.view.frame = NSMakeRect(NSMinX(tile.view.frame), NSMinY(tile.view.frame), size.width, size.height);
    tile.plate.frame = NSMakeRect(0, 0, size.width, tall);
    NSDictionary *insets = @{@"sm":@0.08, @"md":@0.16, @"lg":@0.24};
    CGFloat inset = round(MIN(size.width, tall) * [insets[style[@"inset"] ?: @""] doubleValue]);
    tile.picture.frame = NSInsetRect(tile.plate.bounds, inset, inset);
    BOOL fill = [style[@"fit"] isEqual:@"fill"];
    tile.picture.layer.contentsGravity = fill ? kCAGravityResizeAspectFill : kCAGravityResizeAspect;
    tile.picture.layer.masksToBounds = YES;
    NSColor *solid = viewColor(image[@"fill"]), *tint = viewColor(image[@"tint"]) ?: (isSymbol(image) ? NSColor.labelColor : nil);
    [app.window.appearance performAsCurrentDrawingAppearance:^{
        tile.plate.layer.backgroundColor = [NSColor.labelColor colorWithAlphaComponent:0.06].CGColor;
        tile.picture.layer.backgroundColor = solid.CGColor;
    }];
    NSString *mask = image[@"mask"];
    tile.picture.layer.cornerRadius = [mask isEqual:@"circle"] ? NSWidth(tile.picture.frame) / 2 : [mask isEqual:@"roundedRectangle"] ? 8 : 0;
    static NSUInteger drawn;
    NSString *token = [NSString stringWithFormat:@"%lu", (unsigned long)++drawn];
    tile.picture.identifier = token;
    BOOL small = isSymbol(image) || image[@"text"];
    CGFloat side = MAX(NSWidth(tile.picture.frame), NSHeight(tile.picture.frame)) * (small ? 0.6 : 1);
    tile.picture.layer.contents = nil;
    if (image && !solid) loadPicture(image, side, ^(NSImage *picture) {
        if (![tile.picture.identifier isEqual:token] || !picture) return;
        CGFloat scale = app.window.backingScaleFactor ?: 2;
        NSImage *shown = tint ? tinted(picture, tint) : picture;
        tile.picture.layer.contentsScale = scale;
        if (small) tile.picture.layer.contentsGravity = kCAGravityCenter;
        [app.window.appearance performAsCurrentDrawingAppearance:^{ tile.picture.layer.contents = [shown layerContentsForContentsScale:scale]; }];
        __weak NSView *weak = tile.picture;
        if (!tint) playPicture(image, side, ^BOOL(CGImageRef frame) {
            NSView *view = weak;
            if (![view.identifier isEqual:token] || view.hiddenOrHasHiddenAncestor || !view.window) return NO;
            view.layer.contents = (__bridge id)frame;
            return YES;
        });
    });
    tile.name.stringValue = item[@"title"];
    tile.note.stringValue = item[@"subtitle"];
    tile.name.frame = NSMakeRect(2, tall + 5, size.width - 4, 16);
    tile.note.frame = NSMakeRect(2, tall + ([item[@"title"] length] ? 21 : 5), size.width - 4, 14);
    tile.view.toolTip = item[@"tooltip"];
    tile.selected = index == selectedItem;
    return tile;
}
- (void)mark:(BOOL)reveal {
    for (Tile *tile in _grid.visibleItems) {
        NSIndexPath *path = [_grid indexPathForItem:tile];
        if (path) tile.selected = _groups[path.section][path.item].unsignedIntegerValue == selectedItem;
    }
    if (!reveal) return;
    for (NSUInteger s = 0; s < _groups.count; s++) {
        NSUInteger at = [_groups[s] indexOfObject:@(selectedItem)];
        if (at == NSNotFound) continue;
        NSRect frame = [_grid layoutAttributesForItemAtIndexPath:[NSIndexPath indexPathForItem:at inSection:s]].frame;
        if (!s && at < [[self style:0][@"columns"] unsignedIntegerValue]) frame = NSUnionRect(frame, NSMakeRect(0, 0, 1, 1));
        [_grid scrollRectToVisible:NSInsetRect(frame, 0, -28)];
        return;
    }
}
@end

@implementation TileGrid
- (NSInteger)indexAt:(NSEvent *)event {
    NSIndexPath *path = [self indexPathForItemAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    return path ? tileSource.groups[path.section][path.item].integerValue : -1;
}
- (void)press:(NSEvent *)event code:(uint32_t)code {
    NSInteger index = [self indexAt:event];
    if (index >= 0) emit(code | ((uint32_t)index << 8));
}
- (void)mouseDown:(NSEvent *)event { [self press:event code:event.clickCount > 1 ? 12 : 14]; }
- (void)rightMouseDown:(NSEvent *)event { [self press:event code:15]; }
- (BOOL)acceptsFirstResponder { return NO; }
@end

@interface ProgressLine : NSView
@end
@implementation ProgressLine
- (void)run {
    self.wantsLayer = YES;
    if ([self.layer.sublayers.firstObject animationForKey:@"slide"]) return;
    self.layer.masksToBounds = YES;
    CAGradientLayer *glow = [CAGradientLayer layer];
    glow.frame = NSMakeRect(0, 0, 220, NSHeight(self.bounds));
    glow.startPoint = CGPointMake(0, 0.5);
    glow.endPoint = CGPointMake(1, 0.5);
    [app.window.appearance performAsCurrentDrawingAppearance:^{
        glow.colors = @[(id)NSColor.clearColor.CGColor, (id)[NSColor.labelColor colorWithAlphaComponent:0.55].CGColor, (id)NSColor.clearColor.CGColor];
    }];
    self.layer.sublayers = @[glow];
    if (reduceMotion()) { glow.frame = self.bounds; return; }
    CABasicAnimation *slide = [CABasicAnimation animationWithKeyPath:@"position.x"];
    slide.fromValue = @-110;
    slide.toValue = @(NSWidth(self.bounds) + 110);
    slide.duration = 1.3;
    slide.repeatCount = HUGE_VALF;
    [glow addAnimation:slide forKey:@"slide"];
}
@end

static DetailPane *pane;
static EmptyPane *empty;
static TileGrid *grid;
static NSScrollView *gridScroll;
static ProgressLine *progress;
static NSTextField *pageTitle;
static NSData *gridData;

@interface ScrollWatcher : NSObject
@end
@implementation ScrollWatcher
- (void)scrolled:(NSNotification *)note {
    NSClipView *clip = note.object;
    if (!view[@"more"] || clip.hiddenOrHasHiddenAncestor || requestedMore == (NSInteger)items().count) return;
    if (NSMaxY(clip.bounds) < NSHeight(clip.documentView.frame) - 200) return;
    requestedMore = items().count;
    emit(48);
}
@end
static ScrollWatcher *watcher;

static void build(void) {
    if (pane) return;
    NSRect page = NSMakeRect(0, 0, panelWidth, listHeight);
    pane = [[DetailPane alloc] initWithFrame:page];
    empty = [[EmptyPane alloc] initWithFrame:page];
    grid = [[TileGrid alloc] initWithFrame:page];
    NSCollectionViewFlowLayout *layout = [NSCollectionViewFlowLayout new];
    layout.minimumInteritemSpacing = 10;
    layout.minimumLineSpacing = 12;
    layout.sectionInset = NSEdgeInsetsMake(4, 17, 12, 17);
    grid.collectionViewLayout = layout;
    tileSource = [TileSource new];
    tileSource.grid = grid;
    grid.dataSource = tileSource;
    grid.delegate = tileSource;
    grid.backgroundColors = @[NSColor.clearColor];
    [grid registerClass:Tile.class forItemWithIdentifier:@"Tile"];
    [grid registerClass:TileHeader.class forSupplementaryViewOfKind:NSCollectionElementKindSectionHeader withIdentifier:@"TileHeader"];
    gridScroll = pageScroll();
    gridScroll.frame = page;
    gridScroll.documentView = grid;
    progress = [[ProgressLine alloc] initWithFrame:NSMakeRect(0, listHeight - 1, panelWidth, 1.5)];
    pageTitle = label(@"", NSMakeRect(48, listHeight + 15, panelWidth - 110, 20), 15, NSFontWeightMedium, NSColor.labelColor);
    for (NSView *part in @[pane, empty, gridScroll, extensionForm(), progress, pageTitle]) {
        part.hidden = YES;
        [app.body addSubview:part positioned:NSWindowBelow relativeTo:app.contextPill];
    }
    dissolve(gridScroll, footerInset + 8);
    watcher = [ScrollWatcher new];
    for (NSScrollView *scroll in @[gridScroll, app.scroll]) {
        scroll.contentView.postsBoundsChangedNotifications = YES;
        [NSNotificationCenter.defaultCenter addObserver:watcher selector:@selector(scrolled:) name:NSViewBoundsDidChangeNotification object:scroll.contentView];
    }
}

void prepareExtension(void) {
    if (![kind() isEqual:@"list"] || !view[@"split"]) return;
    app.scroll.frame = NSMakeRect(0, 0, splitWidth, listHeight);
    app.table.tableColumns.firstObject.width = splitWidth;
    dissolve(app.scroll, footerInset + 8);
}

void selectExtension(NSUInteger index) {
    BOOL moved = selectedItem != index;
    selectedItem = index;
    if ([kind() isEqual:@"grid"] && moved) [tileSource mark:YES];
}

void layoutExtension(NSUInteger selected, BOOL waiting) {
    if (!view && !pane) return;
    build();
    selectedItem = selected;
    NSString *type = waiting || app.compact ? nil : kind();
    BOOL filled = items().count > 0, form = [type isEqual:@"form"], detail = [type isEqual:@"detail"];
    BOOL list = [type isEqual:@"list"], tiles = [type isEqual:@"grid"], split = list && filled && view[@"split"];
    if (type) {
        app.detail.hidden = app.tiles.hidden = app.preview.hidden = YES;
        app.scroll.hidden = !(list && filled);
    }
    pane.hidden = !(detail || split);
    pane.frame = split ? NSMakeRect(splitWidth, 0, panelWidth - splitWidth, listHeight) : NSMakeRect(0, 0, panelWidth, listHeight);
    if (!pane.hidden) [pane show:view[@"detail"] ?: @{} split:split];
    empty.hidden = !((list || tiles) && !filled && ![view[@"loading"] boolValue]);
    if (!empty.hidden) [empty show:view[@"empty"]];
    gridScroll.hidden = !(tiles && filled);
    if (!gridScroll.hidden) {
        BOOL fresh = gridData != viewData;
        if (fresh) [tileSource load];
        gridData = viewData;
        if (fresh) [grid layoutSubtreeIfNeeded];
        [tileSource mark:YES];
    }
    BOOL typing = !app.field.hidden;
    app.field.hidden = form || detail;
    showForm(form ? view[@"fields"] : nil);
    if (!form && typing == app.field.hidden) focusInput();
    progress.hidden = !type || ![view[@"loading"] boolValue];
    if (!progress.hidden) [progress run];
    pageTitle.hidden = !(form || detail);
    if (!pageTitle.hidden) pageTitle.stringValue = app.status.stringValue;
}

void bc_detail(const uint8_t *data, size_t len) {
    @autoreleasepool {
        id detail = len ? [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:data length:len] options:0 error:nil] : nil;
        if (![detail isKindOfClass:NSDictionary.class] || !view[@"split"]) return;
        NSMutableDictionary *next = [view mutableCopy];
        next[@"detail"] = detail;
        view = next;
        if (!pane.hidden) [pane show:detail split:YES];
    }
}

BOOL scrollExtension(NSEvent *event) {
    if (!extensionIs(@"detail") || pane.hidden) return NO;
    CGFloat page = listHeight - footerInset - 40;
    switch (event.keyCode) {
        case kVK_DownArrow: [pane scrollBy:44]; return YES;
        case kVK_UpArrow: [pane scrollBy:-44]; return YES;
        case kVK_PageDown: case kVK_Space: [pane scrollBy:event.modifierFlags & NSEventModifierFlagShift ? -page : page]; return YES;
        case kVK_PageUp: [pane scrollBy:-page]; return YES;
    }
    return NO;
}
