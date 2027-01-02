#import "Launcher.h"

// One extension command in the macOS menu bar.
@interface BarItem : NSObject <NSMenuDelegate>
@property NSString *name;
@property NSStatusItem *item;
@property NSData *shown;
@property BOOL picked;
@property NSTask *live;
@end

static NSArray<NSString *> *hostCommand;
static BOOL hostLight;

void bc_bar_host(const uint8_t *argv, size_t len, uint32_t light) {
    hostCommand = [str(argv, len) componentsSeparatedByString:@"\n"];
    hostLight = light != 0;
}

static void wake(void) {
    // The idle loop only wakes for window events.
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint
        modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
}

static void report(NSArray<NSString *> *parts) {
    [app.events addObject:@[@50, [parts componentsJoinedByString:@"\t"]]];
    wake();
}

@implementation BarItem {
    NSArray *_rows;
}
- (void)describe:(NSMenuItem *)item as:(NSDictionary *)entry {
    NSString *title = entry[@"title"], *subtitle = entry[@"subtitle"];
    item.title = title;
    item.attributedTitle = nil;
    if (!entry[@"image"]) item.image = nil;
    NSMutableDictionary *look = [NSMutableDictionary new];
    look[@"shortcut"] = entry[@"shortcut"];
    look[@"image"] = entry[@"image"];
    describeAction(item, look);
    item.representedObject = entry[@"key"];
    item.toolTip = entry[@"tooltip"];
    item.target = self;
    item.action = entry[@"key"] ? @selector(pick:) : NULL;
    item.enabled = entry[@"key"] != nil;
    if (subtitle.length) {
        NSMutableAttributedString *text = [[NSMutableAttributedString alloc] initWithString:title attributes:@{NSFontAttributeName:[NSFont menuFontOfSize:0]}];
        [text appendAttributedString:[[NSAttributedString alloc] initWithString:[@"  " stringByAppendingString:subtitle] attributes:@{
            NSFontAttributeName:[NSFont menuFontOfSize:0], NSForegroundColorAttributeName:NSColor.secondaryLabelColor}]];
        item.attributedTitle = text;
    }
}
- (NSMenuItem *)entry:(NSDictionary *)entry {
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:@"" action:NULL keyEquivalent:@""];
    [self describe:item as:entry];
    return item;
}
// Same rows with new text keep the highlight and any open submenu.
static NSArray *rowShapes(NSArray<NSDictionary *> *entries) {
    NSMutableArray *rows = [NSMutableArray new];
    for (NSDictionary *entry in entries)
        [rows addObject:@[entry[@"kind"], entry[@"shortcut"] ?: @{}, entry[@"alternate"] ? rowShapes(@[entry[@"alternate"]]) : @[], entry[@"items"] ? rowShapes(entry[@"items"]) : @[]]];
    return rows;
}
- (void)update:(NSMenu *)menu with:(NSArray<NSDictionary *> *)entries {
    NSInteger at = 0;
    for (NSDictionary *entry in entries) {
        NSMenuItem *item = [menu itemAtIndex:at++];
        NSString *kind = entry[@"kind"];
        if ([kind isEqual:@"separator"]) continue;
        if ([kind isEqual:@"header"]) { item.title = entry[@"title"]; continue; }
        [self describe:item as:entry];
        if ([kind isEqual:@"menu"]) {
            item.enabled = [entry[@"items"] count] > 0;
            [self update:item.submenu with:entry[@"items"]];
        }
        if (entry[@"alternate"]) [self describe:[menu itemAtIndex:at++] as:entry[@"alternate"]];
    }
}
- (void)fill:(NSMenu *)menu with:(NSArray<NSDictionary *> *)entries {
    menu.autoenablesItems = NO;
    [menu removeAllItems];
    for (NSDictionary *entry in entries) {
        NSString *kind = entry[@"kind"];
        if ([kind isEqual:@"separator"]) [menu addItem:NSMenuItem.separatorItem];
        else if ([kind isEqual:@"header"]) [menu addItem:[NSMenuItem sectionHeaderWithTitle:entry[@"title"]]];
        else if ([kind isEqual:@"menu"]) {
            NSMenuItem *item = [self entry:entry];
            NSArray *inner = entry[@"items"];
            item.enabled = inner.count > 0;
            item.submenu = [[NSMenu alloc] initWithTitle:entry[@"title"]];
            [self fill:item.submenu with:inner];
            [menu addItem:item];
        } else {
            NSMenuItem *item = [self entry:entry];
            if (!item.keyEquivalent.length) item.keyEquivalentModifierMask = 0;
            [menu addItem:item];
            if (!entry[@"alternate"]) continue;
            NSMenuItem *other = [self entry:entry[@"alternate"]];
            other.keyEquivalent = item.keyEquivalent;
            other.keyEquivalentModifierMask = item.keyEquivalentModifierMask | NSEventModifierFlagOption;
            other.alternate = YES;
            [menu addItem:other];
        }
    }
}
- (void)show:(NSDictionary *)view {
    if (!_item) {
        _item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
        _item.autosaveName = [@"extension:" stringByAppendingString:_name];
    }
    NSStatusBarButton *button = _item.button;
    NSDictionary *image = view[@"image"];
    NSString *title = view[@"title"];
    button.title = title;
    button.toolTip = view[@"tooltip"];
    button.accessibilityLabel = title.length ? title : view[@"tooltip"];
    button.font = [NSFont monospacedDigitSystemFontOfSize:0 weight:NSFontWeightRegular];
    button.imagePosition = title.length ? NSImageLeft : NSImageOnly;
    if (!image) button.image = nil;
    __weak NSStatusBarButton *weak = button;
    if (image) loadPicture(image, 18, ^(NSImage *picture) {
        NSColor *tint = viewColor(image[@"tint"]);
        NSImage *copy = tint ? tinted(picture, tint) : picture.copy;
        if (isSymbol(image)) copy.template = !tint;
        else if (copy.size.height > 0) copy.size = NSMakeSize(18 * copy.size.width / copy.size.height, 18);
        weak.image = copy;
    });
    NSArray *entries = view[@"items"];
    if (!entries.count) { _item.menu = nil; return; }
    if (!_item.menu) {
        _item.menu = [NSMenu new];
        _item.menu.delegate = self;
    }
    NSArray *rows = rowShapes(entries);
    if ([_rows isEqual:rows]) [self update:_item.menu with:entries];
    else [self fill:_item.menu with:entries];
    _rows = rows;
}
- (void)receive:(NSData *)line {
    NSDictionary *reply = [NSJSONSerialization JSONObjectWithData:line options:0 error:nil];
    if (![reply isKindOfClass:NSDictionary.class] || ![reply[@"topic"] isEqual:@"bar"]) return;
    NSData *data = [reply[@"view"] dataUsingEncoding:NSUTF8StringEncoding];
    if (!data.length || [_shown isEqual:data]) return;
    NSDictionary *view = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    if (![view isKindOfClass:NSDictionary.class]) return;
    _shown = data;
    [self show:view];
}
- (void)pick:(NSMenuItem *)sender {
    _picked = YES;
    NSString *button = NSApp.currentEvent.type == NSEventTypeRightMouseUp ? @"right" : @"left";
    report(@[@"pick", _name, button, sender.representedObject]);
}
- (void)menuWillOpen:(NSMenu *)menu {
    _picked = NO;
    if (_live || hostCommand.count < 4) return;
    NSTask *task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:hostCommand[0]];
    task.arguments = [hostCommand subarrayWithRange:NSMakeRange(1, hostCommand.count - 1)];
    NSPipe *input = [NSPipe pipe], *output = [NSPipe pipe];
    task.standardInput = input;
    task.standardOutput = output;
    task.standardError = NSFileHandle.fileHandleWithNullDevice;
    NSMutableData *pending = [NSMutableData new];
    __weak BarItem *weak = self;
    // The main queue also runs while a menu is open.
    output.fileHandleForReading.readabilityHandler = ^(NSFileHandle *file) {
        NSData *chunk = file.availableData;
        if (!chunk.length) { file.readabilityHandler = nil; return; }
        [pending appendData:chunk];
        NSRange end;
        while ((end = [pending rangeOfData:[NSData dataWithBytes:"\n" length:1] options:0 range:NSMakeRange(0, pending.length)]).location != NSNotFound) {
            NSData *line = [pending subdataWithRange:NSMakeRange(0, end.location)];
            [pending replaceBytesInRange:NSMakeRange(0, NSMaxRange(end)) withBytes:NULL length:0];
            dispatch_async(dispatch_get_main_queue(), ^{ if (weak.live == task) [weak receive:line]; });
        }
    };
    if (![task launchAndReturnError:nil]) { output.fileHandleForReading.readabilityHandler = nil; return; }
    _live = task;
    NSData *request = [NSJSONSerialization dataWithJSONObject:@{@"op":@"live", @"id":_name, @"light":@(hostLight)} options:0 error:nil];
    [input.fileHandleForWriting writeData:request error:nil];
    [input.fileHandleForWriting writeData:[NSData dataWithBytes:"\n" length:1] error:nil];
}
- (void)menuDidClose:(NSMenu *)menu {
    NSPipe *input = _live.standardInput;
    BOOL kept = _live.running;
    _live = nil;
    [input.fileHandleForWriting closeAndReturnError:nil];
    if (kept) return;
    // A chosen item is reported right after the menu closes, and running it refreshes the menu too.
    dispatch_async(dispatch_get_main_queue(), ^{ if (!self.picked) report(@[@"refresh", self.name]); });
}
@end

// cuebar's own item in the menu bar
@interface AppItem : NSObject <NSMenuDelegate>
@property NSStatusItem *item;
@end

@implementation AppItem
- (NSMenuItem *)add:(NSString *)title to:(NSMenu *)menu action:(SEL)action key:(NSString *)key {
    NSMenuItem *item = [menu addItemWithTitle:title action:action keyEquivalent:key];
    item.target = self;
    item.keyEquivalentModifierMask = key.length ? NSEventModifierFlagCommand : 0;
    return item;
}
- (void)menuNeedsUpdate:(NSMenu *)menu {
    [menu removeAllItems];
    // shows the launcher shortcut, which settings can change
    uint32_t keys = launchKeys();
    NSMenuItem *open = [self add:@"Open Cuebar" to:menu action:@selector(open:) key:keys & 2 ? @" " : @""];
    if (keys & 2) open.keyEquivalentModifierMask = keys & (1u << 22) ? NSEventModifierFlagCommand :
        keys & 8 ? NSEventModifierFlagControl | NSEventModifierFlagOption : NSEventModifierFlagOption;
    [menu addItem:NSMenuItem.separatorItem];
    [self add:@"Settings…" to:menu action:@selector(settings:) key:@","];
    if (app.updates) [self add:@"Check for Updates…" to:menu action:@selector(update:) key:@""];
    [menu addItem:NSMenuItem.separatorItem];
    [self add:@"Quit Cuebar" to:menu action:@selector(quit:) key:@""];
}
- (void)open:(id)sender { emit(55); wake(); }
- (void)settings:(id)sender { emit(55 | 256); wake(); }
- (void)update:(id)sender { bc_update(); }
- (void)quit:(id)sender { emit(11); wake(); }
@end

static AppItem *appItem;

void bc_menu_bar(uint32_t on) {
    @autoreleasepool {
        if (!on) {
            if (appItem.item) [NSStatusBar.systemStatusBar removeStatusItem:appItem.item];
            appItem = nil;
            return;
        }
        if (appItem) return;
        appItem = [AppItem new];
        NSStatusItem *item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
        // the old name, so the item stays where people dragged it
        item.autosaveName = @"bloodcast";
        NSImage *key = [[NSImage alloc] initWithContentsOfFile:[NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"icons/cuebar-menu-bar.png"]];
        key.size = NSMakeSize(20, 18);
        // cargo run has no icons in its bundle
        if (!key) key = [NSImage imageWithSystemSymbolName:@"keyboard" accessibilityDescription:nil];
        key.template = YES;
        key.accessibilityDescription = @"Cuebar";
        item.button.image = key;
        item.button.toolTip = @"Cuebar";
        item.menu = [NSMenu new];
        item.menu.autoenablesItems = NO;
        item.menu.delegate = appItem;
        appItem.item = item;
    }
}

static NSMutableDictionary<NSString *, BarItem *> *bars;

void bc_bar(const uint8_t *id, size_t len, const uint8_t *view, size_t view_len) {
    @autoreleasepool {
        if (!bars) bars = [NSMutableDictionary new];
        NSString *name = str(id, len);
        NSData *data = [NSData dataWithBytes:view length:view_len];
        NSDictionary *next = view_len ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
        if (![next isKindOfClass:NSDictionary.class]) {
            if (bars[name].item) [NSStatusBar.systemStatusBar removeStatusItem:bars[name].item];
            [bars removeObjectForKey:name];
            return;
        }
        BarItem *bar = bars[name];
        if (!bar) {
            bar = bars[name] = [BarItem new];
            bar.name = name;
        }
        if ([bar.shown isEqual:data]) return;
        bar.shown = data;
        [bar show:next];
    }
}
