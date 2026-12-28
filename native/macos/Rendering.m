#import "Launcher.h"

NSImage *glyph(NSString *name, CGFloat size) {
    NSString *cacheKey = [NSString stringWithFormat:@"glyph:%@:%g",name,size];
    NSImage *cached = [app.icons objectForKey:cacheKey];
    if (cached) return cached;
    NSString *path = [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:[NSString stringWithFormat:@"icons/%@.png", name]];
    NSImage *image = [[NSImage alloc] initWithContentsOfFile:path];
    image.template = YES;
    image.size = NSMakeSize(size, size);
    if (image) [app.icons setObject:image forKey:cacheKey];
    return image;
}

NSAttributedString *attachment(NSImage *image, CGFloat offset) {
    NSTextAttachment *item = [NSTextAttachment new];
    item.image = !image.template ? image : [NSImage imageWithSize:image.size flipped:NO drawingHandler:^BOOL(NSRect rect) {
        CGContextRef context = NSGraphicsContext.currentContext.CGContext;
        CGContextBeginTransparencyLayer(context, NULL);
        [image drawInRect:rect];
        [NSColor.labelColor set];
        NSRectFillUsingOperation(rect, NSCompositingOperationSourceIn);
        CGContextEndTransparencyLayer(context);
        return YES;
    }];
    item.bounds = NSMakeRect(0, offset, image.size.width, image.size.height);
    return [NSAttributedString attributedStringWithAttachment:item];
}

NSMutableAttributedString *caption(NSString *name, BOOL muted) {
    return [[NSMutableAttributedString alloc] initWithString:name attributes:@{
        NSFontAttributeName:[NSFont systemFontOfSize:12 weight:NSFontWeightRegular],
        NSForegroundColorAttributeName:muted ? subdued() : NSColor.labelColor
    }];
}

static NSImage *keycaps(NSArray<NSString *> *keys) {
    return [NSImage imageWithSize:NSMakeSize(8 + keys.count * 20 - 2, 18) flipped:NO drawingHandler:^BOOL(__unused NSRect rect) {
        for (NSUInteger i = 0; i < keys.count; i++) {
            NSRect cap = NSMakeRect(8 + i * 20, 0, 18, 18);
            [[NSColor.labelColor colorWithAlphaComponent:0.2] setStroke];
            [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(cap, 0.5, 0.5) xRadius:5.5 yRadius:5.5] stroke];
            NSDictionary *face = @{NSFontAttributeName:[NSFont systemFontOfSize:11 weight:NSFontWeightMedium], NSForegroundColorAttributeName:subdued()};
            NSSize size = [keys[i] sizeWithAttributes:face];
            CGFloat drop = [keys[i] isEqual:@"↵"] ? 1 : 0;
            [keys[i] drawAtPoint:NSMakePoint(NSMidX(cap) - size.width / 2, 9 - size.height / 2 - drop) withAttributes:face];
        }
        return YES;
    }];
}

static NSAttributedString *footerTitle(NSString *title, NSColor *color, NSArray<NSString *> *keys) {
    NSDictionary *style = @{NSFontAttributeName:[NSFont systemFontOfSize:13 weight:NSFontWeightMedium], NSForegroundColorAttributeName:color};
    NSString *shown = title;
    for (NSUInteger end = title.length; end > 1 && [shown sizeWithAttributes:style].width > 260;) {
        end = [title rangeOfComposedCharacterSequenceAtIndex:end - 1].location;
        shown = [[title substringToIndex:end] stringByAppendingString:@"…"];
    }
    NSMutableAttributedString *text = [[NSMutableAttributedString alloc] initWithString:shown attributes:style];
    [text appendAttributedString:attachment(keycaps(keys), -4.5)];
    return text;
}

void bc_compact(uint32_t on) { app.compact = on; }

void bc_masked(uint32_t on) {
    NSTextField *old = app.field;
    if ([old isKindOfClass:NSSecureTextField.class] == (on != 0)) return;
    app.updating = YES;
    NSTextField *field = [app searchField:on ? NSSecureTextField.class : NSTextField.class];
    field.frame = old.frame;
    field.hidden = old.hidden;
    [old.superview replaceSubview:old with:field];
    old.stringValue = @"";
    app.field = field;
    app.updating = NO;
    if (app.window.keyWindow) focusInput();
}

static void fitWindow(void) {
    NSRect frame = app.window.frame;
    CGFloat height = app.compact ? compactHeight : panelHeight;
    if (NSHeight(frame) == height) return;
    frame.origin.y += NSHeight(frame) - height;
    frame.size.height = height;
    [app.window setFrame:frame display:YES];
    placeToast();
}

static NSImage *appIcon(void);

static void layoutFooter(NSString *status, NSString *action) {
    CGFloat actionWidth = 0;
    app.actionPill.hidden = !action.length;
    static BOOL submitting;
    BOOL form = extensionIs(@"form");
    if (action.length && form == submitting && [app.primary.accessibilityLabel isEqual:action]) {
        actionWidth = NSWidth(app.actionPill.frame);
    } else if (action.length) {
        app.primary.attributedTitle = footerTitle(action, NSColor.labelColor, form ? @[@"⌘", @"↵"] : @[@"↵"]);
        submitting = form;
        app.actions.attributedTitle = footerTitle(@"Actions", ink(0.55), @[@"⌘", @"K"]);
        [app.primary setAccessibilityLabel:action];
        CGFloat first = ceil(app.primary.attributedTitle.size.width) + 18;
        CGFloat second = ceil(app.actions.attributedTitle.size.width) + 18;
        actionWidth = first + second + 10;
        app.actionPill.frame = NSMakeRect(panelWidth - pillMargin - actionWidth, pillMargin, actionWidth, pillHeight);
        app.primary.frame = NSMakeRect(4, 4, first, 28);
        app.actions.frame = NSMakeRect(6 + first, 4, second, 28);
    }
    BOOL home = !app.depth && [status isEqual:@"Bloodcast"];
    app.launcherMenu.hidden = !home;
    app.mark.hidden = app.status.hidden = home;
    app.status.stringValue = status;
    app.contextPill.toolTip = home ? nil : status;
    NSString *resources = NSBundle.mainBundle.resourcePath;
    if (!home && !app.compact) app.mark.image = app.layout == 1 ? icon([resources stringByAppendingPathComponent:@"icons/store.png"], 0xed4556) :
        app.layout == 4 ? icon([resources stringByAppendingPathComponent:@"icons/emoji-smile.png"], 0xf0a92e) : appIcon();
    CGFloat text = MIN(ceil(app.status.fittingSize.width), panelWidth - actionWidth - 3 * pillMargin - 48);
    app.contextPill.frame = NSMakeRect(pillMargin, pillMargin, home ? pillHeight : text + 46, pillHeight);
    app.status.frame = NSMakeRect(34, 10, text, 16);
}

void showUpdateBadge(void) {
    app.updateBadge.hidden = !app.availableVersion;
    [app.launcherMenu setAccessibilityLabel:app.availableVersion ? @"Bloodcast Menu, update available" : @"Bloodcast Menu"];
}

void dissolve(NSView *view, CGFloat band) {
    CAGradientLayer *mask = [view.layer.mask isKindOfClass:CAGradientLayer.class] ? (CAGradientLayer *)view.layer.mask : [CAGradientLayer layer];
    BOOL flipped = view.layer.contentsAreFlipped;
    CGFloat height = NSHeight(view.bounds);
    mask.frame = view.bounds;
    mask.startPoint = CGPointMake(0.5, flipped ? 1 : 0);
    mask.endPoint = CGPointMake(0.5, flipped ? 0 : 1);
    mask.colors = @[(id)NSColor.clearColor.CGColor, (id)[NSColor.blackColor colorWithAlphaComponent:0.22].CGColor, (id)NSColor.blackColor.CGColor];
    mask.locations = @[@0, @(band * 0.6 / height), @(band / height)];
    view.layer.mask = mask;
}

// One small bitmap in the window's own colours, instead of every size in the app's icon file.
static NSImage *flattened(NSImage *source, CGFloat side) {
    CGFloat scale = app.window.backingScaleFactor ?: 2;
    CGColorSpaceRef space = app.window.colorSpace.CGColorSpace ?: NSColorSpace.sRGBColorSpace.CGColorSpace;
    CGContextRef context = CGBitmapContextCreate(NULL, side * scale, side * scale, 8, 0, space, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Host);
    if (!context) return source;
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:context flipped:NO];
    NSGraphicsContext.currentContext.imageInterpolation = NSImageInterpolationHigh;
    [source drawInRect:NSMakeRect(0, 0, side * scale, side * scale)];
    [NSGraphicsContext restoreGraphicsState];
    CGImageRef bitmap = CGBitmapContextCreateImage(context);
    CGContextRelease(context);
    NSImage *image = [[NSImage alloc] initWithCGImage:bitmap size:NSMakeSize(side, side)];
    CGImageRelease(bitmap);
    return image;
}

static NSImage *appIcon(void) {
    NSImage *image = [app.icons objectForKey:@"app"];
    if (image) return image;
    image = flattened(NSApp.applicationIconImage, 18);
    [app.icons setObject:image forKey:@"app"];
    return image;
}

NSImage *icon(NSString *path, uint32_t rgb) {
    NSString *key = [NSString stringWithFormat:@"%u:%@", rgb, path];
    NSImage *cached = [app.icons objectForKey:key];
    if (cached) return cached;
    NSImage *image;
    if (rgb) {
        NSImage *glyph = [[NSImage alloc] initWithContentsOfFile:path];
        NSColor *color = [NSColor colorWithSRGBRed:((rgb >> 16) & 255) / 255.0 green:((rgb >> 8) & 255) / 255.0 blue:(rgb & 255) / 255.0 alpha:1];
        image = [NSImage imageWithSize:NSMakeSize(24, 24) flipped:NO drawingHandler:^BOOL(NSRect rect) {
            [color setFill];
            [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:6 yRadius:6] fill];
            [glyph drawInRect:NSInsetRect(rect, 3.5, 3.5)];
            return YES;
        }];
    } else {
        if ([@[@"png",@"jpg",@"jpeg",@"icns",@"webp"] containsObject:path.pathExtension.lowercaseString]) {
            CGImageSourceRef source = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], NULL);
            if (source) {
                NSDictionary *options = @{
                    (id)kCGImageSourceCreateThumbnailFromImageAlways:@YES,
                    (id)kCGImageSourceThumbnailMaxPixelSize:@(app.layout == 3 ? 192 : 64),
                    (id)kCGImageSourceCreateThumbnailWithTransform:@YES
                };
                CGImageRef thumbnail = CGImageSourceCreateThumbnailAtIndex(source, 0, (__bridge CFDictionaryRef)options);
                if (thumbnail) {
                    image = [[NSImage alloc] initWithCGImage:thumbnail size:NSZeroSize];
                    CGImageRelease(thumbnail);
                }
                CFRelease(source);
            }
        }
        if (!image) image = flattened([NSWorkspace.sharedWorkspace iconForFile:path], app.layout == 3 ? 96 : 24);
    }
    if (image) [app.icons setObject:image forKey:key];
    return image;
}

NSImage *avatar(NSString *path) {
    NSImage *source = icon(path, 0);
    CGFloat side = MIN(source.size.width, source.size.height);
    if (side <= 0) return nil;
    NSRect crop = NSMakeRect((source.size.width - side) * 0.5, (source.size.height - side) * 0.5, side, side);
    return [NSImage imageWithSize:NSMakeSize(17, 17) flipped:NO drawingHandler:^BOOL(NSRect bounds) {
        [[NSBezierPath bezierPathWithOvalInRect:bounds] addClip];
        [source drawInRect:bounds fromRect:crop operation:NSCompositingOperationSourceOver fraction:1];
        return YES;
    }];
}

void bc_begin(uint32_t light, uint32_t glass, uint32_t depth, const uint8_t *q, size_t qlen, const uint8_t *p, size_t plen, const uint8_t *f, size_t flen) {
    @autoreleasepool {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        app.updating = YES;
        NSAppearanceName appearance = light ? NSAppearanceNameAqua : NSAppearanceNameDarkAqua;
        if (![app.window.appearance.name isEqual:appearance]) app.window.appearance = [NSAppearance appearanceNamed:appearance];
        [app material:glass];
        app.body.layer.backgroundColor = app.glass ? [NSColor colorWithWhite:light ? 1.0 : 0.065 alpha:0.30].CGColor : NSColor.clearColor.CGColor;
        NSString *query = str(q, qlen);
        if (![app.events.lastObject isKindOfClass:NSString.class] && ![app.field.stringValue isEqual:query]) app.field.stringValue = query;
        NSString *placeholder = str(p, plen);
        if (![app.field.placeholderAttributedString.string isEqual:placeholder]) {
            app.field.placeholderAttributedString = [[NSAttributedString alloc] initWithString:placeholder attributes:@{
                NSForegroundColorAttributeName:ink(0.54),
                NSFontAttributeName:app.field.font
            }];
        }
        app.direction = app.shown ? (depth > app.depth) - (depth < app.depth) : 0;
        app.depth = depth;
        app.back.hidden = !depth;
        app.filter.hidden = !flen;
        app.filter.identifier = str(f, flen);
        [app.filter setAccessibilityLabel:app.filter.identifier];
        [app.avatars removeAllObjects];
        [app.cards removeAllObjects];
        app.nextRows = [NSMutableArray new];
        [app.positions removeAllObjects];
    }
}

void bc_layout(uint32_t mode, const uint8_t *t, size_t tl, const uint8_t *p, size_t pl, const uint8_t *m, size_t ml) {
    @autoreleasepool {
        NSUInteger columns = mode == 3 ? MAX(2, MIN(8, str(m,ml).integerValue)) : 0;
        if (app.layout != mode || app.columns != columns) showSkeleton(NO);
        app.columns = columns;
        app.thumbnail.hidden = YES;
        app.thumbnail.image = nil;
        app.reading.enclosingScrollView.hidden = NO;
        app.layout = mode;
        app.platform.hidden = mode != 1;
        NSMutableAttributedString *category = caption(@"", NO);
        if (mode == 1) {
            [category appendAttributedString:attachment(glyph(@"list", 15), -3)];
            [category appendAttributedString:caption(@"  ", NO)];
            NSInteger selected = str(m, ml).integerValue;
            app.platform.tag = selected;
            NSString *value = selected == 1 ? @"macOS" : selected == 2 ? @"Windows" : @"All Platforms";
            [app.platform setAccessibilityLabel:value];
            app.platform.toolTip = value;
            NSMutableAttributedString *platform = caption(@"", NO);
            [platform appendAttributedString:attachment(glyph(@"globe", 15), -3)];
            [platform appendAttributedString:caption(@"  ", YES)];
            [platform appendAttributedString:attachment(glyph(@"chevron-down", 12), -2)];
            app.platform.attributedTitle = platform;
        }
        if (mode == 4) {
            [category appendAttributedString:attachment(glyph(@"grid-3x3", 15), -3)];
            [category appendAttributedString:caption(@"  ", NO)];
        }
        BOOL ask = [app.filter.identifier isEqual:@"Ask AI"];
        if (@available(macOS 26, *)) app.filter.bordered = app.glass && !ask;
        app.filter.tag = ask ? 7 : 33;
        if (ask) {
            [category appendAttributedString:[[NSAttributedString alloc] initWithString:@"Ask AI" attributes:@{NSFontAttributeName:[NSFont systemFontOfSize:13], NSForegroundColorAttributeName:ink(0.5)}]];
            [category appendAttributedString:attachment(keycaps(@[@"⇥"]), -4.5)];
        } else {
            [category appendAttributedString:caption([app.filter.identifier stringByAppendingString:@"  "], NO)];
            [category appendAttributedString:attachment(glyph(@"chevron-down", 13), -2)];
        }
        app.filter.attributedTitle = category;
        CGFloat below = NSHeight(app.body.bounds) - panelHeight;
        CGFloat right = mode == 1 ? panelWidth - 76 : panelWidth - 14;
        CGFloat filterWidth = ceil(category.size.width) + 24;
        app.filter.frame = NSMakeRect(right - filterWidth, below + 436, filterWidth, 28);
        CGFloat left = app.back.hidden ? 17 : 48;
        app.field.frame = NSMakeRect(left, below + 437, right - left - (app.filter.hidden ? 0 : filterWidth + 6), 24);
        app.preview.hidden = mode != 2;
        CGFloat width = mode == 2 ? 317 : panelWidth;
        app.scroll.frame = NSMakeRect(0, 0, width, listHeight);
        for (NSView *view in @[app.scroll, app.tiles, app.emojiScroll, app.detail]) dissolve(view, footerInset + 8);
        app.table.tableColumns.firstObject.width = width;
        app.table.doubleAction = mode == 2 ? @selector(choose:) : NULL;
        app.heading.stringValue = str(t,tl);
        app.info.stringValue = str(m,ml);
        NSString *text = str(p,pl);
        if (![app.reading.string isEqual:text]) {
            app.reading.string = text;
            [app.reading scrollRangeToVisible:NSMakeRange(0, 0)];
        }
    }
}

void bc_thumbnail(const uint8_t *data, size_t len) {
    @autoreleasepool {
        app.thumbnail.image = [[NSImage alloc] initWithData:[NSData dataWithBytes:data length:len]];
        app.thumbnail.hidden = !app.thumbnail.image;
        app.reading.enclosingScrollView.hidden = !!app.thumbnail.image;
    }
}

static void layoutTiles(uint32_t selected) {
    NSUInteger cols = app.columns;
    NSView *doc = app.tiles.documentView;
    doc.subviews = @[];
    CGFloat width = floor((panelWidth - 22) / (CGFloat)cols);
    CGFloat height = MAX(listHeight - footerInset, ceil(app.positions.count / (CGFloat)cols) * 103 + 14);
    doc.frame = NSMakeRect(0, 0, panelWidth - 4, height);
    for (NSUInteger i = 0; i < app.positions.count; i++) {
        NSArray *item = app.rows[app.positions[i].unsignedIntegerValue];
        HoverButton *tile = [HoverButton buttonWithTitle:item[1] target:app action:@selector(tile:)];
        tile.frame = NSMakeRect(9 + (i % cols) * width, height - (i / cols + 1) * 103, width - 4, 98);
        tile.font = [NSFont systemFontOfSize:12];
        tile.bordered = NO;
        tile.tag = i;
        tile.imagePosition = NSImageAbove;
        tile.imageScaling = NSImageScaleProportionallyUpOrDown;
        tile.image = icon(item[4], [item[5] unsignedIntValue]);
        tile.toolTip = item[2];
        tile.wantsLayer = YES;
        tile.layer.cornerRadius = 9;
        if (i == selected) {
            tile.restingShade = 0.14;
            tile.layer.backgroundColor = [(app.window.appearance.name == NSAppearanceNameDarkAqua ? NSColor.whiteColor : NSColor.blackColor) colorWithAlphaComponent:0.14].CGColor;
        }
        [doc addSubview:tile];
        if (i == selected) [doc scrollRectToVisible:tile.frame];
    }
}

void bc_row(uint32_t i, const uint8_t *g, size_t gl, const uint8_t *t, size_t tl, const uint8_t *s, size_t sl, const uint8_t *m, size_t ml, const uint8_t *p, size_t pl, uint32_t rgb) {
    @autoreleasepool {
        if (gl) [app.nextRows addObject:str(g, gl)];
        [app.positions addObject:@(app.nextRows.count)];
        [app.nextRows addObject:@[@(i), str(t, tl), str(s, sl), str(m, ml), str(p, pl), @(rgb)]];
    }
}

void bc_accessory(uint32_t index, const uint8_t *avatar, size_t len) {
    @autoreleasepool {
        if (len) app.avatars[@(index)] = str(avatar, len);
    }
}

void bc_card(uint32_t index, const uint8_t *left, size_t ll, const uint8_t *note, size_t nl, const uint8_t *right, size_t rl, const uint8_t *detail, size_t dl) {
    @autoreleasepool { app.cards[@(index)] = @[str(left, ll), str(note, nl), str(right, rl), str(detail, dl)]; }
}

static NSTextField *answerText(NSString *value, NSRect frame) {
    CGFloat size = 26;
    while (size > 17 && [value sizeWithAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:size weight:NSFontWeightMedium]}].width > NSWidth(frame) - 6) size -= 1;
    NSFont *font = [NSFont systemFontOfSize:size weight:NSFontWeightMedium];
    NSMutableParagraphStyle *style = [NSMutableParagraphStyle new];
    style.alignment = NSTextAlignmentCenter;
    BOOL wraps = [value sizeWithAttributes:@{NSFontAttributeName:font}].width > NSWidth(frame) - 6;
    style.lineBreakMode = wraps ? NSLineBreakByWordWrapping : NSLineBreakByTruncatingTail;
    NSMutableAttributedString *text = [[NSMutableAttributedString alloc] initWithString:value attributes:@{NSFontAttributeName:font, NSForegroundColorAttributeName:NSColor.labelColor, NSParagraphStyleAttributeName:style}];
    NSSet *joiners = [NSSet setWithArray:@[@"in", @"to", @"of", @"off", @"on", @"and", @"as", @"at", @"by", @"for", @"from", @"until", @"since", @"between", @"with", @"is", @"are", @"i", @"til", @"af", @"+", @"-", @"*", @"/", @"×", @"÷", @"="]];
    NSUInteger at = 0;
    for (NSString *word in [value componentsSeparatedByString:@" "]) {
        if (at && [joiners containsObject:word.lowercaseString]) [text addAttribute:NSForegroundColorAttributeName value:ink(0.5) range:NSMakeRange(at, word.length)];
        at += word.length + 1;
    }
    CGFloat height = ceil((font.ascender - font.descender + font.leading) * (wraps ? 2 : 1)) + 3;
    NSTextField *field = label(@"", NSMakeRect(NSMinX(frame), NSMidY(frame) - height / 2, NSWidth(frame), height), size, NSFontWeightMedium, NSColor.labelColor);
    if (wraps) {
        field.maximumNumberOfLines = 2;
        field.cell.truncatesLastVisibleLine = YES;
    }
    field.attributedStringValue = text;
    return field;
}

NSView *answerCard(NSArray<NSString *> *card, CGFloat width) {
    NSView *view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, width, cardHeight + cardGap)];
    CGFloat half = (width - cardInset * 2) / 2;
    for (NSUInteger side = 0; side < 2; side++) {
        CGFloat x = cardInset + side * half + 14;
        [view addSubview:answerText(card[side * 2], NSMakeRect(x, cardGap + 48, half - 28, 32))];
        NSTextField *note = label(card[side * 2 + 1], NSMakeRect(x, cardGap + 27, half - 28, 17), 13, NSFontWeightRegular, ink(0.55));
        note.alignment = NSTextAlignmentCenter;
        [view addSubview:note];
    }
    NSImage *arrow = [NSImage imageWithSystemSymbolName:@"arrow.right" accessibilityDescription:nil];
    NSImageView *mark = [NSImageView imageViewWithImage:[arrow imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:13 weight:NSFontWeightRegular]]];
    mark.contentTintColor = ink(0.5);
    mark.frame = NSMakeRect(width / 2 - 10, cardGap + 41, 20, 20);
    [view addSubview:mark];
    view.accessibilityElement = YES;
    view.accessibilityRole = NSAccessibilityStaticTextRole;
    view.accessibilityLabel = [NSString stringWithFormat:@"%@, %@, equals %@, %@", card[0], card[1], card[2], card[3]];
    return view;
}

void showSkeleton(BOOL loading) {
    if (!loading) {
        [app.skeleton removeFromSuperview];
        app.skeleton = nil;
        return;
    }
    if (app.skeleton) return;
    NSView *view = [[NSView alloc] initWithFrame:app.scroll.frame];
    view.wantsLayer = YES;
    view.layer.masksToBounds = YES;
    [view setAccessibilityElement:NO];
    [app.body addSubview:view positioned:NSWindowBelow relativeTo:app.contextPill];
    app.skeleton = view;
    CGFloat top = NSHeight(view.bounds);
    BOOL store = app.layout == 1;
    NSBezierPath *shapes = [NSBezierPath bezierPath];
    void (^bar)(CGFloat, CGFloat, CGFloat, CGFloat, CGFloat) = ^(CGFloat x, CGFloat y, CGFloat w, CGFloat h, CGFloat radius) {
        [shapes appendBezierPathWithRoundedRect:NSMakeRect(x, top - y - h, w, h) xRadius:radius yRadius:radius];
    };
    if (app.layout == 3) {
        CGFloat width = floor((panelWidth - 22) / app.columns);
        for (NSUInteger i = 0; i < app.columns * 3; i++) {
            CGFloat x = 7 + (i % app.columns + 0.5) * width, y = (i / app.columns) * 103;
            bar(x - 24, y + 19, 48, 48, 11);
            bar(x - 34, y + 78, 68, 9, 4.5);
        }
    } else {
        bar(19, 10, 84, 9, 4.5);
        CGFloat pitch = store ? 54 : 40;
        for (NSInteger i = 0; 27 + i * pitch < top; i++) {
            CGFloat y = 27 + (i + 0.5) * pitch;
            bar(17, y - 12, 24, 24, 6);
            bar(53, y - (store ? 14 : 5), 88 + (i * 47) % 105, 10, 5);
            if (store) {
                bar(53, y + 6, 315 + (i * 113) % 218, 8, 4);
                bar(panelWidth - 112, y - 4, 55, 8, 4);
                bar(panelWidth - 36, y - 8.5, 17, 17, 8.5);
            } else bar(panelWidth - 95, y - 4, 76, 8, 4);
        }
    }
    CAShapeLayer *mask = [CAShapeLayer layer];
    mask.frame = view.bounds;
    mask.path = shapes.CGPath;
    [app.window.appearance performAsCurrentDrawingAppearance:^{
        mask.fillColor = [NSColor.labelColor colorWithAlphaComponent:0.14].CGColor;
    }];
    [view.layer addSublayer:mask];
    dissolve(view, footerInset + 8);
    if (!reduceMotion()) {
        CABasicAnimation *pulse = [CABasicAnimation animationWithKeyPath:@"opacity"];
        pulse.fromValue = @0.48;
        pulse.toValue = @1;
        pulse.duration = 0.75;
        pulse.autoreverses = YES;
        pulse.repeatCount = HUGE_VALF;
        pulse.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
        [mask addAnimation:pulse forKey:@"loading"];
    }
}

static void selectResult(uint32_t selected, NSInteger before, NSPoint origin) {
    if (!app.emojiScroll.hidden) [app.emoji select:selected];
    if (selected < app.positions.count) {
        NSInteger r = app.positions[selected].integerValue;
        [app.table selectRowIndexes:[NSIndexSet indexSetWithIndex:r] byExtendingSelection:NO];
        if (app.layout == 1 && before == r && ![app.events.lastObject isKindOfClass:NSString.class]) {
            [app.scroll.contentView scrollToPoint:origin];
        } else [app.table scrollRowToVisible:selected ? r : 0];
    }
}

void bc_select(uint32_t selected, const uint8_t *s, size_t sl, const uint8_t *a, size_t al) {
    @autoreleasepool {
        app.updating = YES;
        NSString *status = str(s, sl), *action = str(a, al);
        if (![app.status.stringValue isEqual:status] || ![app.primary.accessibilityLabel isEqual:action] || app.actionPill.hidden != !al)
            layoutFooter(status, action);
        selectResult(selected, app.table.selectedRow, app.scroll.contentView.bounds.origin);
        selectExtension(selected);
        app.updating = NO;
    }
}

void bc_end(uint32_t selected, const uint8_t *s, size_t sl, const uint8_t *a, size_t al, const uint8_t *d, size_t dl, uint32_t loading) {
    @autoreleasepool {
        BOOL expanding = !app.compact && NSHeight(app.window.frame) == compactHeight;
        fitWindow();
        layoutFooter(str(s, sl), str(a, al));
        [(NSTextView *)app.field.currentEditor setInsertionPointColor:NSColor.labelColor];
        app.detail.hidden = !dl;
        app.contextPill.hidden = app.compact;
        app.scroll.hidden = app.compact || loading || dl > 0 || app.layout >= 3;
        app.emojiScroll.hidden = dl > 0 || app.layout != 4;
        app.tiles.hidden = loading || app.layout != 3 || dl > 0;
        BOOL resolved = app.skeleton && !loading;
        showSkeleton(loading);
        app.text.string = str(d, dl);
        NSInteger before = app.table.selectedRow;
        NSPoint origin = app.scroll.contentView.bounds.origin;
        prepareExtension();
        [app replaceRows:app.nextRows];
        app.nextRows = nil;
        if (!app.tiles.hidden) layoutTiles(selected);
        selectResult(selected, before, origin);
        layoutExtension(selected, loading);
        app.updating = NO;
        [CATransaction commit];
        if (loading) {
            if (app.direction) arrive(app.skeleton, app.direction * 14, 0, 0.17);
        } else if (app.direction || resolved || expanding) {
            for (NSView *view in @[app.scroll, app.tiles, app.emojiScroll, app.preview, app.detail])
                if (!view.hidden) arrive(view, app.direction * 14, 0, app.direction ? 0.17 : 0.11);
        }
    }
}
