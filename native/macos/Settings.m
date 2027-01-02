#import "Launcher.h"
#import "ShortcutKey.h"
#import <ServiceManagement/ServiceManagement.h>

typedef NS_ENUM(NSInteger, SettingsPage) { General, Appearance, Clipboard, Emoji, Extensions, AskAI };
typedef NS_ENUM(NSInteger, LauncherDestination) {
    Hotkeys = 1, ClipboardHistory, EncryptedHistory, Store, ManageExtensions, Welcome, AskQuestion, EmojiPicker
};

// the emoji page's values, as the app last sent them
static uint32_t emojiTone, emojiFrequent;
static BOOL emojiFailed;
static NSString *emojiHotkey = @"", *emojiNote = @"";

// modifiers the way macOS menus show them, in their usual order
static NSString *modifierSymbols(NSEventModifierFlags held) {
    return [NSString stringWithFormat:@"%@%@%@%@", held & NSEventModifierFlagControl ? @"⌃" : @"",
            held & NSEventModifierFlagOption ? @"⌥" : @"", held & NSEventModifierFlagShift ? @"⇧" : @"",
            held & NSEventModifierFlagCommand ? @"⌘" : @""];
}

// a saved shortcut like Ctrl+Cmd+Space the way macOS menus show it, ⌃⌘ Space
static NSString *shortcutSymbols(NSString *shortcut) {
    NSString *key = shortcut, *modifiers = @"";
    NSRange last = [shortcut rangeOfString:@"+" options:NSBackwardsSearch];
    if ([shortcut hasSuffix:@"++"]) {
        key = @"+";
        modifiers = [shortcut substringToIndex:shortcut.length - 2];
    } else if (last.location != NSNotFound) {
        key = [shortcut substringFromIndex:NSMaxRange(last)];
        modifiers = [shortcut substringToIndex:last.location];
    }
    NSDictionary *symbols = @{@"Ctrl": @"⌃", @"Option": @"⌥", @"Alt": @"⌥", @"Shift": @"⇧", @"Cmd": @"⌘"};
    NSMutableString *text = [NSMutableString new];
    for (NSString *part in [modifiers componentsSeparatedByString:@"+"]) [text appendString:symbols[part] ?: @""];
    NSDictionary *arrows = @{@"Left": @"←", @"Right": @"→", @"Up": @"↑", @"Down": @"↓"};
    key = arrows[key.capitalizedString] ?: key;
    if (key.length > 1) [text appendString:@" "];
    [text appendString:key];
    return text;
}

// records a shortcut from the keys pressed while it has focus
@interface ShortcutRecorder : NSButton
@property(nonatomic) BOOL recording;
@property(nonatomic, copy) NSString *shortcut;
@property(copy) void (^recorded)(NSString *shortcut);
- (void)record:(NSEvent *)event;
- (void)taken;
@end

@implementation ShortcutRecorder

+ (instancetype)recorder {
    ShortcutRecorder *recorder = [self buttonWithTitle:@"" target:nil action:@selector(toggle:)];
    recorder.target = recorder;
    return recorder;
}

- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)canBecomeKeyView { return YES; }

- (void)show:(NSString *)title {
    self.title = title;
    self.accessibilityValue = title;
}

- (void)setShortcut:(NSString *)shortcut {
    _shortcut = [shortcut copy];
    if (!_recording) [self show:_shortcut.length ? shortcutSymbols(_shortcut) : @"Record Shortcut"];
}

- (void)setRecording:(BOOL)recording {
    _recording = recording;
    self.bezelColor = recording ? NSColor.controlAccentColor : nil;
    [self show:recording ? @"Press a Shortcut…" : _shortcut.length ? shortcutSymbols(_shortcut) : @"Record Shortcut"];
}

- (void)toggle:(id)sender {
    self.recording = !_recording;
    if (_recording) [self.window makeFirstResponder:self];
}

- (void)finish:(NSString *)shortcut {
    self.recording = NO;
    self.shortcut = shortcut;
    if (_recorded) _recorded(shortcut);
}

- (void)record:(NSEvent *)event {
    if (event.isARepeat) return;
    NSEventModifierFlags held = shortcutModifiers(event);
    if (!held && event.keyCode == kVK_Escape) { self.recording = NO; return; }
    if (!held && event.keyCode == kVK_Tab) { self.recording = NO; [super keyDown:event]; return; }
    if (!held && (event.keyCode == kVK_Delete || event.keyCode == kVK_ForwardDelete)) { [self finish:@""]; return; }
    NSString *pressed = pressedShortcut(event, YES);
    if (!pressed) {
        NSBeep();
        [self show:@"Hold ⌃, ⌥ or ⌘ Too"];
        return;
    }
    [self finish:pressed];
}

- (void)keyDown:(NSEvent *)event {
    if (_recording) [self record:event];
    else [super keyDown:event];
}

// shortcuts with command come here before keyDown
- (BOOL)performKeyEquivalent:(NSEvent *)event {
    if (!_recording || event.type != NSEventTypeKeyDown || self.window.firstResponder != self) return [super performKeyEquivalent:event];
    [self record:event];
    return YES;
}

- (void)flagsChanged:(NSEvent *)event {
    if (!_recording) { [super flagsChanged:event]; return; }
    NSString *held = modifierSymbols(shortcutModifiers(event));
    [self show:held.length ? [held stringByAppendingString:@" …"] : @"Press a Shortcut…"];
}

- (BOOL)resignFirstResponder {
    if (_recording) self.recording = NO;
    return [super resignFirstResponder];
}

- (void)taken {
    NSBeep();
    [self show:@"Cuebar Already Uses That"];
}

@end

@interface SettingsWindow : Preferences <NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate, NSToolbarDelegate>
@property NSSearchField *search;
@property NSTableView *list;
@property NSView *detail;
@property NSArray<NSNumber *> *matches;
@property SettingsPage page;
@property BOOL light, glass, history, encrypted, extensions, trusted;
@property SMAppServiceStatus login;
@property AutomationAccess automation;
@property uint32_t flags;
@property NSMutableSet<NSString *> *opened;
- (void)extensionsChanged;
- (void)keysChanged;
- (void)emojiChanged;
- (void)permissionsChanged;
@property NSMutableArray<NSString *> *codexModels, *claudeModels;
@end

// Installed extensions with their commands, as the app describes them.
static NSArray<NSDictionary *> *installed;

// The document grows downwards from the toolbar, including at the minimum window size.
@interface SettingsDocument : NSView
@end
@implementation SettingsDocument
- (BOOL)isFlipped { return YES; }
@end

@interface SettingsGroup : NSStackView
@end
@implementation SettingsGroup
// A layer's own fill and border, because Core Animation draws a bitmap this large on the GPU.
- (BOOL)wantsUpdateLayer { return YES; }
- (void)updateLayer {
    BOOL contrast = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast;
    self.layer.cornerRadius = 12.5;
    self.layer.backgroundColor = [NSColor.labelColor colorWithAlphaComponent:0.035].CGColor;
    self.layer.borderWidth = 1;
    self.layer.borderColor = [NSColor.separatorColor colorWithAlphaComponent:contrast ? 0.5 : 0.085].CGColor;
}
@end

static NSTextField *settingText(NSString *text, CGFloat size, NSFontWeight weight, NSColor *color) {
    NSTextField *field = [NSTextField wrappingLabelWithString:text];
    field.font = [NSFont systemFontOfSize:size weight:weight];
    field.textColor = color;
    [field setContentCompressionResistancePriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationVertical];
    return field;
}

static NSStackView *vertical(NSArray<NSView *> *items, CGFloat gap) {
    NSStackView *stack = [NSStackView stackViewWithViews:items];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = gap;
    return stack;
}

static NSView *tintedRow(NSString *name, NSString *hint, NSColor *tint, NSView *control) {
    NSView *line = [NSView new];
    NSStackView *text = vertical(@[settingText(name, 13, NSFontWeightRegular, NSColor.labelColor)], 3);
    if (hint) [text addArrangedSubview:settingText(hint, 12, NSFontWeightRegular, tint)];
    text.translatesAutoresizingMaskIntoConstraints = control.translatesAutoresizingMaskIntoConstraints = NO;
    [line addSubview:text];
    [line addSubview:control];
    NSLayoutPriority sizing = [control isKindOfClass:NSPopUpButton.class] ? NSLayoutPriorityDefaultHigh : NSLayoutPriorityRequired;
    [control setContentHuggingPriority:sizing forOrientation:NSLayoutConstraintOrientationHorizontal];
    [control setContentCompressionResistancePriority:sizing forOrientation:NSLayoutConstraintOrientationHorizontal];
    [NSLayoutConstraint activateConstraints:@[
        [line.heightAnchor constraintGreaterThanOrEqualToConstant:44],
        [control.trailingAnchor constraintEqualToAnchor:line.trailingAnchor constant:-14],
        [control.centerYAnchor constraintEqualToAnchor:line.centerYAnchor],
        [text.leadingAnchor constraintEqualToAnchor:line.leadingAnchor constant:14],
        [text.trailingAnchor constraintEqualToAnchor:control.leadingAnchor constant:-16],
        [text.centerYAnchor constraintEqualToAnchor:line.centerYAnchor],
        [text.topAnchor constraintGreaterThanOrEqualToAnchor:line.topAnchor constant:10]
    ]];
    return line;
}

static NSView *row(NSString *name, NSString *hint, NSView *control) {
    return tintedRow(name, hint, NSColor.secondaryLabelColor, control);
}

static NSView *listRow(NSArray<NSView *> *leading, NSString *name, NSString *hint, NSArray<NSView *> *trailing, CGFloat inset, CGFloat height) {
    NSStackView *text = vertical(@[settingText(name, 13, NSFontWeightRegular, NSColor.labelColor)], 2);
    if (hint.length) [text addArrangedSubview:settingText(hint, 12, NSFontWeightRegular, NSColor.secondaryLabelColor)];
    for (NSTextField *line in text.arrangedSubviews) { line.maximumNumberOfLines = 1; line.lineBreakMode = NSLineBreakByTruncatingTail; }
    NSView *gap = [NSView new];
    [gap setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *line = [NSStackView stackViewWithViews:[[leading arrayByAddingObjectsFromArray:@[text, gap]] arrayByAddingObjectsFromArray:trailing]];
    line.alignment = NSLayoutAttributeCenterY;
    line.spacing = 10;
    line.edgeInsets = NSEdgeInsetsMake(0, inset, 0, 14);
    [line.heightAnchor constraintEqualToConstant:height].active = YES;
    return line;
}

static NSView *group(NSArray<NSView *> *rows) {
    SettingsGroup *box = [SettingsGroup new];
    box.orientation = NSUserInterfaceLayoutOrientationVertical;
    box.alignment = NSLayoutAttributeCenterX;
    box.spacing = 0;
    for (NSView *line in rows) {
        if (box.arrangedSubviews.count) {
            NSBox *separator = [NSBox new];
            separator.boxType = NSBoxSeparator;
            [box addArrangedSubview:separator];
            [separator.widthAnchor constraintEqualToAnchor:box.widthAnchor constant:-28].active = YES;
        }
        [box addArrangedSubview:line];
        [line.widthAnchor constraintEqualToAnchor:box.widthAnchor].active = YES;
    }
    return box;
}

static NSView *section(NSString *name, NSArray<NSView *> *rows) {
    NSTextField *title = settingText(name, 13, NSFontWeightSemibold, NSColor.labelColor);
    if (@available(macOS 26, *)) title.accessibilityRole = NSAccessibilityHeadingRole;
    NSView *box = group(rows);
    NSStackView *stack = vertical(@[title, box], 8);
    [box.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
    return stack;
}

@implementation SettingsWindow

- (NSArray<NSString *> *)titles {
    return @[@"General", @"Appearance", @"Clipboard", @"Emoji", @"Extensions", @"Ask AI"];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tableView { return _matches.count; }

- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column row:(NSInteger)index {
    NSInteger page = _matches[index].integerValue;
    NSString *title = self.titles[page];
    NSArray *symbols = @[@"gearshape.fill", @"circle.lefthalf.filled", @"doc.on.clipboard.fill", @"face.smiling.inverse", @"puzzlepiece.extension.fill", @"sparkles"];
    NSArray *colors = @[NSColor.systemGrayColor, NSColor.systemBlueColor, NSColor.systemOrangeColor, NSColor.systemYellowColor,
                        NSColor.systemPurpleColor, NSColor.systemIndigoColor];
    NSTableCellView *cell = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, column.width, 32)];
    NSView *tile = [[NSView alloc] initWithFrame:NSMakeRect(3, 5, 22, 22)];
    tile.wantsLayer = YES;
    tile.layer.cornerRadius = 5;
    tile.layer.cornerCurve = kCACornerCurveContinuous;
    tile.layer.backgroundColor = [colors[page] CGColor];
    NSImage *symbol = [NSImage imageWithSystemSymbolName:symbols[page] accessibilityDescription:nil];
    cell.imageView = [NSImageView imageViewWithImage:[symbol imageWithSymbolConfiguration:
        [NSImageSymbolConfiguration configurationWithPointSize:13 weight:NSFontWeightMedium]]];
    cell.imageView.frame = NSMakeRect(1, 1, 20, 20);
    cell.imageView.contentTintColor = NSColor.whiteColor;
    [tile addSubview:cell.imageView];
    [cell addSubview:tile];
    NSTextField *name = label(title, NSMakeRect(33, 7, 120, 18), 13, NSFontWeightRegular, NSColor.labelColor);
    [cell addSubview:name];
    cell.textField = name;
    cell.accessibilityLabel = title;
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification *)note {
    if (_list.selectedRow < 0 || _list.selectedRow >= (NSInteger)_matches.count) return;
    _page = _matches[_list.selectedRow].integerValue;
    [self showPage];
}

- (void)controlTextDidChange:(NSNotification *)note { [self filterPages]; }

- (void)filterPages {
    NSArray *terms = @[@"general keyboard open launcher shortcut hotkeys aliases apps applications index refresh updates version welcome snippets expand keyword text replacement typing spotlight command cmd space replace menu bar status icon tray background login startup boot permissions accessibility automation privacy automatic download install quit exit",
                       @"appearance theme light dark translucent background glass transparency compact mode size window",
                       @"clipboard history privacy encrypted storage copy paste",
                       @"emoji symbols picker smiley keyboard shortcut hotkey skin tone frequently used recent",
                       @"extensions raycast store manage install uninstall remove disable commands configure folder plugins",
                       @"ask ai default provider apple intelligence ollama codex cli claude code openai anthropic model terminal gpt opus sonnet haiku fable reasoning effort thinking"];
    NSMutableArray *results = [NSMutableArray new];
    NSString *query = [_search.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    NSArray *words = [query componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    for (NSInteger i = 0; i < terms.count; i++) {
        BOOL match = YES;
        for (NSString *word in words) {
            if (word.length && ![terms[i] localizedCaseInsensitiveContainsString:word]) { match = NO; break; }
        }
        if (match) [results addObject:@(i)];
    }
    _matches = results;
    [_list reloadData];
    if (!_matches.count) { [self showPage]; return; }
    NSUInteger selected = [_matches indexOfObject:@(_page)];
    NSInteger index = selected == NSNotFound ? 0 : (NSInteger)selected;
    if (_list.selectedRow == index) {
        _page = _matches[index].integerValue;
        [self showPage];
    } else [_list selectRowIndexes:[NSIndexSet indexSetWithIndex:index] byExtendingSelection:NO];
}

- (void)sendEvent:(NSEvent *)event {
    // a shortcut being recorded gets every key, escape and command f too
    if (event.type == NSEventTypeKeyDown && [self.firstResponder isKindOfClass:ShortcutRecorder.class] &&
        ((ShortcutRecorder *)self.firstResponder).recording) {
        [(ShortcutRecorder *)self.firstResponder record:event];
        return;
    }
    if (event.type == NSEventTypeKeyDown) {
        if (shortcutModifiers(event) == NSEventModifierFlagCommand && [shortcutKey(event) isEqual:@"f"]) {
            ((NSSplitViewController *)self.contentViewController).splitViewItems.firstObject.collapsed = NO;
            [self makeFirstResponder:_search];
            [_search selectText:nil];
            return;
        }
        if (event.keyCode == kVK_Escape && _search.stringValue.length) {
            _search.stringValue = @"";
            [self filterPages];
            return;
        }
        if (self.firstResponder == _search.currentEditor && _matches.count &&
            (event.keyCode == kVK_DownArrow || event.keyCode == kVK_Return)) {
            [self makeFirstResponder:_list];
            return;
        }
    }
    [super sendEvent:event];
}

- (NSButton *)button:(NSString *)title destination:(LauncherDestination)destination {
    NSButton *button = [NSButton buttonWithTitle:title target:self action:@selector(openPage:)];
    button.tag = destination;
    return button;
}

- (void)openPage:(NSButton *)sender {
    self.destination = (uint32_t)sender.tag;
    [self performClose:nil];
}

- (NSSwitch *)toggle:(NSString *)title code:(NSInteger)code value:(BOOL)value {
    NSSwitch *toggle = [NSSwitch new];
    toggle.tag = code;
    toggle.state = value ? NSControlStateValueOn : NSControlStateValueOff;
    toggle.target = self;
    toggle.action = @selector(changeSetting:);
    toggle.accessibilityLabel = title;
    return toggle;
}

- (void)changeSetting:(NSSwitch *)sender {
    BOOL on = sender.state == NSControlStateValueOn;
    if (sender.tag == 17) {
        if (!on && _encrypted) {
            NSAlert *alert = [NSAlert new];
            alert.messageText = @"Turn off clipboard history?";
            alert.informativeText = @"This clears recent and pinned items and removes the encrypted archive from this Mac.";
            [alert addButtonWithTitle:@"Cancel"];
            [alert addButtonWithTitle:@"Turn Off"].hasDestructiveAction = YES;
            if ([alert runModal] != NSAlertSecondButtonReturn) {
                sender.state = NSControlStateValueOn;
                return;
            }
        }
        _history = on;
        if (!on) _encrypted = NO;
    }
    if (sender.tag == 18) _glass = on;
    if (sender.tag == 39) _extensions = on;
    if (sender.tag == 46) _flags = (_flags & ~(1u << 20)) | (on ? 1u << 20 : 0);
    if (sender.tag == 52) _flags = (_flags & ~(1u << 21)) | (on ? 1u << 21 : 0);
    if (sender.tag == 54) _flags = (_flags & ~(1u << 23)) | (on ? 1u << 23 : 0);
    if (sender.tag == 56) _flags = (_flags & ~(1u << 24)) | (on ? 1u << 24 : 0);
    emit((uint32_t)sender.tag | (on ? 256 : 0));
    if (sender.tag == 52 && on) openPermissionGuide(PermissionAccess);
    // the launcher answers a new shortcut with keysChanged
    if (sender.tag != 18 && sender.tag != 46 && sender.tag != 52 && sender.tag != 54 && sender.tag != 56) [self showPage];
}

- (void)changeLogin:(NSSwitch *)sender {
    BOOL on = sender.state == NSControlStateValueOn;
    SMAppService *service = SMAppService.mainAppService;
    NSError *error;
    BOOL done = on ? [service registerAndReturnError:&error] : [service unregisterAndReturnError:&error];
    if (!done && service.status != SMAppServiceStatusRequiresApproval) {
        sender.state = on ? NSControlStateValueOff : NSControlStateValueOn;
        NSAlert *alert = [NSAlert new];
        alert.messageText = on ? @"Couldn’t open Cuebar at login" : @"Couldn’t stop opening Cuebar at login";
        alert.informativeText = error.localizedDescription ?: @"Try again from System Settings → General → Login Items.";
        [alert runModal];
    }
    if (on && service.status == SMAppServiceStatusRequiresApproval) openPermissionGuide(PermissionLogin);
    [self redrawLater];
}

- (void)allow:(NSButton *)sender { openPermissionGuide(sender.tag); }

- (void)changeUpdates:(NSSwitch *)sender {
    setUpdateHabit((uint32_t)sender.tag, sender.state == NSControlStateValueOn);
    if (sender.tag == 1) [self redrawLater];
}

- (void)becomeKeyWindow {
    [super becomeKeyWindow];
    [self permissionsChanged];
}

// access and login items change in system settings
- (void)permissionsChanged {
    if (!_detail || _page != General || !_matches.count) return;
    if (_trusted != accessAllowed() || _login != SMAppService.mainAppService.status) [self showPage];
    __weak SettingsWindow *weak = self;
    readAutomation(^(AutomationAccess access) {
        if (weak.automation == access) return;
        weak.automation = access;
        [weak redrawLater];
    });
}

- (NSView *)permissionRow:(Permission)permission name:(NSString *)name hint:(NSString *)hint allowed:(BOOL)allowed blocked:(BOOL)blocked {
    NSControl *status = blocked ? [NSButton buttonWithTitle:@"Allow…" target:self action:@selector(allow:)] :
        settingText(allowed ? @"Allowed" : @"Asks when needed", 13, NSFontWeightMedium, NSColor.secondaryLabelColor);
    status.tag = permission;
    status.cell.accessibilityLabel = blocked ? [@"Allow " stringByAppendingString:name] :
        [name stringByAppendingString:allowed ? @" allowed" : @" asks when needed"];
    return row(name, hint, status);
}

- (void)chooseLook:(LookChoice *)sender {
    _light = sender.light;
    for (LookChoice *choice in sender.superview.subviews) {
        if ([choice isKindOfClass:LookChoice.class]) choice.chosen = choice.light == _light;
    }
    emit(16 | (_light ? 256 : 0));
}

- (void)checkUpdates:(id)sender { bc_update(); }

- (NSArray<NSView *> *)generalPage {
    NSImageView *iconView = [NSImageView imageViewWithImage:NSApp.applicationIconImage];
    iconView.imageScaling = NSImageScaleProportionallyUpOrDown;
    [iconView.widthAnchor constraintEqualToConstant:60].active = YES;
    [iconView.heightAnchor constraintEqualToConstant:60].active = YES;
    NSString *version = NSBundle.mainBundle.infoDictionary[@"CFBundleShortVersionString"];
    NSString *build = (_flags & 128) && version ? [@"Version " stringByAppendingString:version] : @"Local build";
    NSStackView *identity = vertical(@[settingText(@"Cuebar", 17, NSFontWeightSemibold, NSColor.labelColor),
                                      settingText(build, 12, NSFontWeightRegular, NSColor.secondaryLabelColor)], 3);
    NSButton *info = _flags & 128 ? [NSButton buttonWithTitle:@"Check for Updates…" target:self action:@selector(checkUpdates:)] :
                                   [self button:@"Welcome Tour…" destination:Welcome];
    NSStackView *header = [NSStackView stackViewWithViews:@[iconView, identity, [NSView new], info]];
    header.alignment = NSLayoutAttributeCenterY;
    header.spacing = 10;
    header.edgeInsets = NSEdgeInsetsMake(10, 10, 10, 14);
    [header.heightAnchor constraintEqualToConstant:80].active = YES;
    BOOL replace = (_flags & (1u << 23)) != 0, replaced = (_flags & (1u << 22)) != 0;
    NSString *key = replaced ? @"⌘ Space" : _flags & 8 ? @"⌃ ⌥ Space" : _flags & 2 ? @"⌥ Space" : @"Not registered";
    NSTextField *shortcut = settingText(key, 13, NSFontWeightMedium, NSColor.secondaryLabelColor);
    shortcut.accessibilityLabel = @"Open Cuebar";
    NSString *spotlight = replace && !replaced ? @"Another app uses ⌘ Space, so Cuebar keeps its usual shortcut." :
        @"Open Cuebar with ⌘ Space. Spotlight gets it back when you turn this off or quit Cuebar.";
    _trusted = accessAllowed();
    NSButton *refresh = [NSButton buttonWithTitle:@"Refresh Now" target:app action:@selector(button:)];
    refresh.tag = 20;
    NSButton *quit = [NSButton buttonWithTitle:@"Quit" target:app action:@selector(button:)];
    quit.tag = 11;
    NSMutableArray *sections = [@[
        group(@[header]),
        section(@"Keyboard", @[
            row(@"Open Cuebar", nil, shortcut),
            row(@"Replace Spotlight", spotlight, [self toggle:@"Replace Spotlight" code:54 value:replace]),
            row(@"Hotkeys and aliases", @"Assign shortcuts to apps and commands.", [self button:@"Manage…" destination:Hotkeys]),
            row(@"Expand snippets", _trusted ? @"Type a snippet’s keyword in any app to replace it with the snippet." :
                @"Needs Accessibility access below.",
                [self toggle:@"Expand snippets" code:52 value:(_flags & (1u << 21)) != 0])
        ]),
        section(@"Background", @[
            [self loginRow],
            row(@"Show in menu bar", @"Open Cuebar, its settings or quit from the menu bar.",
                [self toggle:@"Show in menu bar" code:56 value:(_flags & (1u << 24)) != 0])
        ]),
        section(@"Permissions", @[
            [self permissionRow:PermissionAccess name:@"Accessibility" hint:@"Paste, expand snippets, arrange windows and read selected text."
                allowed:_trusted blocked:!_trusted],
            [self permissionRow:PermissionAutomation name:@"Automation" hint:@"Restart, empty the Trash and run other system commands."
                allowed:_automation == AutomationAllowed blocked:_automation == AutomationBlocked]
        ])
    ] mutableCopy];
    if (_flags & 128) [sections addObject:[self updatesSection]];
    [sections addObjectsFromArray:@[
        section(@"Applications and extensions", @[
            row(@"Refresh index", @"Cuebar checks for application changes in the background every minute.", refresh)
        ]),
        group(@[row(@"Quit Cuebar", replaced ? @"Spotlight gets ⌘ Space back until Cuebar opens again." :
                    @"Cuebar keeps running in the background so it opens instantly.", quit)])
    ]];
    return sections;
}

- (NSView *)loginRow {
    _login = SMAppService.mainAppService.status;
    BOOL bundled = NSBundle.mainBundle.bundleIdentifier != nil;
    NSSwitch *toggle = [self toggle:@"Open at login" code:0
                              value:_login == SMAppServiceStatusEnabled || _login == SMAppServiceStatusRequiresApproval];
    toggle.action = @selector(changeLogin:);
    toggle.enabled = bundled;
    NSString *hint = !bundled ? @"Only the installed app can open at login." :
        _login == SMAppServiceStatusRequiresApproval ? @"Allow Cuebar in System Settings → General → Login Items." :
        @"Start Cuebar in the background when you log in.";
    return row(@"Open at login", hint, toggle);
}

- (NSView *)updatesSection {
    uint32_t habits = updateHabits();
    NSSwitch *check = [self toggle:@"Check for updates automatically" code:1 value:(habits & 1) != 0];
    check.action = @selector(changeUpdates:);
    NSSwitch *install = [self toggle:@"Install updates automatically" code:2 value:(habits & 2) != 0];
    install.action = @selector(changeUpdates:);
    install.enabled = (habits & 1) && (habits & 4);
    return section(@"Updates", @[
        row(@"Check automatically", @"Look for a new version once a day.", check),
        row(@"Install automatically", @"Download updates in the background and install them when Cuebar quits.", install)
    ]);
}

- (NSArray<NSView *> *)appearancePage {
    NSStackView *looks = [NSStackView new];
    looks.distribution = NSStackViewDistributionFillEqually;
    looks.spacing = 10;
    for (NSInteger i = 0; i < 2; i++) {
        LookChoice *choice = [LookChoice new];
        choice.light = i == 0;
        choice.chosen = choice.light == _light;
        choice.bordered = NO;
        choice.accessibilityLabel = choice.light ? @"Light" : @"Dark";
        choice.accessibilityRole = NSAccessibilityRadioButtonRole;
        choice.target = self;
        choice.action = @selector(chooseLook:);
        [choice.heightAnchor constraintEqualToConstant:186].active = YES;
        [looks addArrangedSubview:choice];
    }
    BOOL reduced = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency;
    NSSwitch *glass = [self toggle:@"Translucent background" code:18 value:_glass];
    glass.enabled = !reduced;
    NSStackView *picker = vertical(@[settingText(@"Launcher appearance", 13, NSFontWeightSemibold, NSColor.labelColor), looks], 10);
    [looks.widthAnchor constraintEqualToAnchor:picker.widthAnchor].active = YES;
    return @[
        picker,
        group(@[row(@"Translucent background", reduced ? @"Reduce Transparency is on in System Settings." :
                   @"Show the desktop through the launcher.", glass),
                row(@"Compact mode", @"Show only the search bar until you type or press ↓.",
                    [self toggle:@"Compact mode" code:46 value:(_flags & (1u << 20)) != 0])])
    ];
}

- (NSArray<NSView *> *)clipboardPage {
    NSString *history = _encrypted ? @"Turning this off deletes the saved archive and clears all entries." :
        @"Remember up to 50 recent texts, images and file references on this Mac.";
    NSButton *browse = [self button:@"Open History…" destination:ClipboardHistory];
    browse.enabled = _history;
    return @[
        section(@"History", @[
            row(@"Clipboard history", history, [self toggle:@"Clipboard history" code:17 value:_history]),
            row(@"Recent and pinned items", nil, browse)
        ]),
        section(@"Storage", @[
            row(@"Encrypted history", _encrypted ? @"Saved on this Mac with the key in Keychain." :
                @"Save entries between sessions. Enabling this also turns on clipboard history.",
                [self button:_encrypted ? @"Remove Archive…" : @"Enable…" destination:EncryptedHistory])
        ])
    ];
}

- (void)clearEmojiShortcut:(id)sender { [app.events addObject:@[@58, @""]]; }

- (void)toneChanged:(NSPopUpButton *)sender {
    emojiTone = (uint32_t)sender.indexOfSelectedItem;
    emit(59 | (emojiTone << 8));
}

- (void)clearFrequent:(id)sender {
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"Clear frequently used emoji?";
    alert.informativeText = @"The picker starts learning which ones you use again.";
    [alert addButtonWithTitle:@"Cancel"];
    [alert addButtonWithTitle:@"Clear"].hasDestructiveAction = YES;
    if ([alert runModal] == NSAlertSecondButtonReturn) emit(60);
}

- (NSArray<NSView *> *)emojiPage {
    ShortcutRecorder *recorder = [ShortcutRecorder recorder];
    recorder.shortcut = emojiHotkey;
    recorder.accessibilityLabel = @"Emoji picker shortcut";
    recorder.recorded = ^(NSString *shortcut) { [app.events addObject:@[@58, shortcut]]; };
    [recorder.widthAnchor constraintGreaterThanOrEqualToConstant:160].active = YES;
    NSStackView *keys = [NSStackView stackViewWithViews:@[recorder]];
    keys.spacing = 4;
    if (emojiHotkey.length) {
        NSButton *clear = [NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:@"xmark.circle.fill" accessibilityDescription:nil]
                                             target:self action:@selector(clearEmojiShortcut:)];
        clear.bordered = NO;
        clear.contentTintColor = NSColor.tertiaryLabelColor;
        clear.accessibilityLabel = @"Remove emoji picker shortcut";
        [keys insertArrangedSubview:clear atIndex:0];
    }
    BOOL failed = emojiFailed && emojiNote.length;
    NSString *hint = emojiNote.length ? emojiNote : @"Click, then press the keys. Works in any app.";
    NSPopUpButton *tone = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [tone addItemsWithTitles:@[@"✋  Default", @"✋🏻  Light", @"✋🏼  Medium-Light", @"✋🏽  Medium", @"✋🏾  Medium-Dark", @"✋🏿  Dark"]];
    [tone selectItemAtIndex:MIN(emojiTone, 5u)];
    tone.accessibilityLabel = @"Skin tone";
    tone.target = self;
    tone.action = @selector(toneChanged:);
    NSButton *forget = [NSButton buttonWithTitle:@"Clear…" target:self action:@selector(clearFrequent:)];
    forget.enabled = emojiFrequent > 0;
    NSString *remembered = !emojiFrequent ? @"Emoji you pick often show up first." :
        emojiFrequent == 1 ? @"1 emoji remembered on this Mac." :
        [NSString stringWithFormat:@"%u emoji remembered on this Mac.", emojiFrequent];
    return @[
        group(@[row(@"Emoji and symbols", @"Search by name, meaning or related words.",
                    [self button:@"Open Picker…" destination:EmojiPicker])]),
        section(@"Keyboard", @[
            tintedRow(@"Open the emoji picker", hint, failed ? NSColor.systemRedColor : NSColor.secondaryLabelColor, keys)
        ]),
        section(@"Picker", @[
            row(@"Skin tone", @"Used for emoji that come in different skin tones. An emoji’s actions can change it too.", tone),
            row(@"Frequently used", remembered, forget)
        ])
    ];
}

- (void)emojiChanged { if (_page == Emoji && _matches.count) [self showPage]; }

- (NSArray<NSView *> *)extensionsPage {
    NSButton *folder = [NSButton buttonWithTitle:@"Open in Finder…" target:app action:@selector(button:)];
    folder.tag = 19;
    NSButton *store = [self button:@"Browse…" destination:Store];
    store.enabled = _extensions;
    NSMutableArray *sections = [@[
        section(@"Raycast extensions", @[
            row(@"Enable extensions", _extensions ? @"Turning this off hides the Store and keeps installed extensions on disk." :
                @"The extension runtime downloads on first use.", [self toggle:@"Enable extensions" code:39 value:_extensions]),
            row(@"Extension Store", @"Only install extensions from authors you trust.", store)
        ])
    ] mutableCopy];
    if (_extensions) {
        NSMutableArray *rows = [NSMutableArray new];
        for (NSDictionary *entry in installed) {
            [rows addObject:[self extensionRow:entry]];
            if ([_opened containsObject:entry[@"id"]])
                for (NSDictionary *command in entry[@"commands"]) [rows addObject:[self commandRow:command of:entry]];
        }
        if (!rows.count) [rows addObject:row(@"No extensions yet", @"The ones you install appear here.", [NSView new])];
        [sections addObject:section(@"Installed", rows)];
    }
    [sections addObject:section(@"Storage", @[row(@"Extensions folder", nil, folder)])];
    return sections;
}

- (NSSwitch *)enabler:(NSDictionary *)entry {
    NSSwitch *toggle = [NSSwitch new];
    toggle.controlSize = NSControlSizeSmall;
    toggle.identifier = entry[@"id"];
    toggle.state = [entry[@"on"] boolValue] ? NSControlStateValueOn : NSControlStateValueOff;
    toggle.target = self;
    toggle.action = @selector(enable:);
    toggle.accessibilityLabel = [@"Enable " stringByAppendingString:entry[@"title"]];
    return toggle;
}

- (NSView *)extensionRow:(NSDictionary *)entry {
    NSString *name = entry[@"title"], *path = entry[@"icon"];
    BOOL open = [_opened containsObject:entry[@"id"]];
    NSUInteger count = [entry[@"commands"] count];
    NSButton *more = [NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:open ? @"chevron.down" : @"chevron.right" accessibilityDescription:nil]
        target:self action:@selector(expand:)];
    more.bordered = NO;
    more.contentTintColor = NSColor.secondaryLabelColor;
    more.identifier = entry[@"id"];
    more.accessibilityLabel = [open ? @"Hide commands of " : @"Show commands of " stringByAppendingString:name];
    [more.widthAnchor constraintEqualToConstant:16].active = YES;
    NSImageView *picture = [NSImageView imageViewWithImage:path.length ? icon(path, 0) : [NSImage imageWithSystemSymbolName:@"puzzlepiece.extension.fill" accessibilityDescription:nil]];
    picture.imageScaling = NSImageScaleProportionallyUpOrDown;
    picture.alphaValue = [entry[@"on"] boolValue] ? 1 : 0.45;
    [picture.widthAnchor constraintEqualToConstant:26].active = [picture.heightAnchor constraintEqualToConstant:26].active = YES;
    NSPopUpButton *menu = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:YES];
    menu.bordered = NO;
    menu.imagePosition = NSImageOnly;
    ((NSPopUpButtonCell *)menu.cell).arrowPosition = NSPopUpNoArrow;
    menu.accessibilityLabel = [@"Actions for " stringByAppendingString:name];
    [menu addItemWithTitle:@""];
    menu.lastItem.image = [NSImage imageWithSystemSymbolName:@"ellipsis.circle" accessibilityDescription:nil];
    for (NSArray *action in @[@[@"Configure…", @"configure"], @[@"Show in Finder", @"reveal"], @[@"Uninstall…", @"uninstall"]]) {
        if ([action[1] isEqual:@"uninstall"]) [menu.menu addItem:NSMenuItem.separatorItem];
        NSMenuItem *item = [menu.menu addItemWithTitle:action[0] action:@selector(manage:) keyEquivalent:@""];
        item.target = self;
        item.representedObject = @[action[1], entry[@"id"]];
        if ([action[1] isEqual:@"uninstall"]) item.attributedTitle = [[NSAttributedString alloc] initWithString:action[0] attributes:@{
            NSForegroundColorAttributeName:NSColor.systemRedColor, NSFontAttributeName:[NSFont menuFontOfSize:0]}];
    }
    return listRow(@[more, picture], name, [NSString stringWithFormat:count == 1 ? @"%lu command" : @"%lu commands", (unsigned long)count],
                   @[menu, [self enabler:entry]], 10, 50);
}

- (NSView *)commandRow:(NSDictionary *)command of:(NSDictionary *)entry {
    NSSwitch *toggle = [self enabler:command];
    toggle.enabled = [entry[@"on"] boolValue];
    return listRow(@[], command[@"title"], command[@"note"], @[toggle], 72, [command[@"note"] length] ? 46 : 36);
}

- (void)expand:(NSButton *)sender {
    if (!_opened) _opened = [NSMutableSet new];
    if ([_opened containsObject:sender.identifier]) [_opened removeObject:sender.identifier];
    else [_opened addObject:sender.identifier];
    [self showPage];
}

- (void)manage:(NSMenuItem *)sender { [app.events addObject:@[@51, [sender.representedObject componentsJoinedByString:@"\t"]]]; }

- (void)enable:(NSSwitch *)sender {
    NSNumber *on = @(sender.state == NSControlStateValueOn);
    [app.events addObject:@[@51, [NSString stringWithFormat:@"%@\t%@", on.boolValue ? @"enable" : @"disable", sender.identifier]]];
}

- (void)extensionsChanged { if (_page == Extensions && _matches.count) [self redrawLater]; }

- (void)keysChanged { if (_page == General && _matches.count) [self redrawLater]; }

- (void)redrawLater {
    // Let a switch finish moving before its row is drawn again.
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    [self performSelector:@selector(redraw:) withObject:@(_page) afterDelay:0.25];
}

- (void)redraw:(NSNumber *)page { if (self.visible && _page == page.integerValue && _matches.count) [self showPage]; }

- (void)providerChanged:(NSPopUpButton *)sender {
    uint32_t provider = (uint32_t)sender.indexOfSelectedItem;
    _flags = (_flags & ~(7u << 9)) | (provider << 9);
    emit(41 | (provider << 8));
}

- (NSPopUpButton *)modelPicker:(NSArray<NSString *> *)models name:(NSString *)name code:(NSInteger)code {
    NSPopUpButton *picker = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    picker.tag = code;
    picker.target = self;
    picker.action = @selector(modelChanged:);
    picker.accessibilityLabel = name;
    picker.cell.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [picker.widthAnchor constraintEqualToConstant:192].active = YES;
    [picker addItemWithTitle:@"Automatic"];
    [picker.menu addItem:NSMenuItem.separatorItem];
    for (NSUInteger i = 1; i < models.count; i++) [picker addItemWithTitle:models[i]];
    [picker.menu addItem:NSMenuItem.separatorItem];
    [picker addItemWithTitle:@"Custom…"];
    [picker selectItemWithTitle:models.firstObject.length ? models.firstObject : @"Automatic"];
    picker.toolTip = picker.titleOfSelectedItem;
    return picker;
}

- (void)modelChanged:(NSPopUpButton *)sender {
    NSMutableArray *models = sender.tag == 42 ? _codexModels : _claudeModels;
    NSString *model = sender.indexOfSelectedItem == 0 ? @"" : sender.titleOfSelectedItem;
    if (sender.selectedItem == sender.lastItem) {
        NSString *old = models.firstObject;
        [sender selectItemWithTitle:old.length ? old : @"Automatic"];
        NSAlert *alert = [NSAlert new];
        alert.messageText = [@"Custom " stringByAppendingString:sender.accessibilityLabel];
        alert.informativeText = @"Enter the model ID accepted by the command line tool.";
        NSTextField *field = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 300, 24)];
        field.stringValue = old;
        field.placeholderString = @"Model ID";
        field.accessibilityLabel = @"Model ID";
        alert.accessoryView = field;
        alert.window.initialFirstResponder = field;
        [alert addButtonWithTitle:@"Use Model"];
        [alert addButtonWithTitle:@"Cancel"];
        NSCharacterSet *invalid = [NSCharacterSet characterSetWithRange:NSMakeRange(33, 94)].invertedSet;
        do {
            if ([alert runModal] != NSAlertFirstButtonReturn) return;
            model = [field.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
            if (model.length && model.length <= 256 && ![model hasPrefix:@"-"] && ![model isEqual:@"Automatic"] &&
                [model rangeOfCharacterFromSet:invalid].location == NSNotFound) break;
            alert.informativeText = @"Use 1–256 printable ASCII characters without spaces or a leading dash.";
            NSBeep();
        } while (YES);
        if (![models containsObject:model]) {
            [models addObject:model];
            [sender insertItemWithTitle:model atIndex:sender.numberOfItems - 2];
        }
        [sender selectItemWithTitle:model];
    }
    sender.toolTip = sender.titleOfSelectedItem;
    if ([model isEqual:models.firstObject]) return;
    models[0] = model;
    [app.events addObject:@[@(sender.tag), model]];
}

- (NSPopUpButton *)effortPicker:(NSString *)name code:(NSInteger)code shift:(NSInteger)shift {
    NSPopUpButton *picker = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    picker.tag = code;
    picker.target = self;
    picker.action = @selector(effortChanged:);
    picker.accessibilityLabel = name;
    [picker.widthAnchor constraintEqualToConstant:192].active = YES;
    [picker addItemsWithTitles:@[@"Automatic", @"Low", @"Medium", @"High", @"Extra High", @"Max"]];
    [picker selectItemAtIndex:(_flags >> shift) & 7];
    return picker;
}

- (void)effortChanged:(NSPopUpButton *)sender {
    uint32_t effort = (uint32_t)sender.indexOfSelectedItem;
    NSInteger shift = sender.tag == 44 ? 14 : 17;
    _flags = (_flags & ~(7u << shift)) | (effort << shift);
    emit((uint32_t)sender.tag | (effort << 8));
}

- (NSArray<NSView *> *)aiPage {
    NSPopUpButton *provider = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [provider addItemsWithTitles:@[@"Apple Intelligence", @"Ollama", @"Codex CLI", @"Claude Code", @"OpenAI", @"Anthropic"]];
    [provider selectItemAtIndex:(_flags >> 9) & 7];
    provider.accessibilityLabel = @"Default Ask AI provider";
    provider.target = self;
    provider.action = @selector(providerChanged:);
    NSPopUpButton *codex = [self modelPicker:_codexModels name:@"Codex CLI model" code:42];
    NSPopUpButton *claude = [self modelPicker:_claudeModels name:@"Claude Code model" code:43];
    return @[
        group(@[
            row(@"Default provider", @"Press Tab in the launcher to ask this provider.", provider),
            row(@"Ask a question", nil, [self button:@"Open Ask AI…" destination:AskQuestion])
        ]),
        section(@"Codex CLI", @[
            row(@"Model", _flags & 4096 ? @"Installed · Sign in with codex login." : @"Install Codex CLI, then reopen Settings.", codex),
            row(@"Reasoning effort", nil, [self effortPicker:@"Codex CLI reasoning effort" code:44 shift:14])
        ]),
        section(@"Claude Code", @[
            row(@"Model", _flags & 8192 ? @"Installed · Sign in with claude auth login." : @"Install Claude Code, then reopen Settings.", claude),
            row(@"Reasoning effort", nil, [self effortPicker:@"Claude Code reasoning effort" code:45 shift:17])
        ]),
        settingText(@"Automatic uses your environment override or the tool’s default. Higher effort takes longer and uses more of your plan. These tools may send questions to a remote model. Usage charges may apply.", 12, NSFontWeightRegular, NSColor.secondaryLabelColor)
    ];
}

- (void)showPage {
    self.title = _matches.count ? self.titles[_page] : @"Search";
    NSArray *sections;
    if (!_matches.count) sections = @[settingText(@"No matching settings", 15, NSFontWeightMedium, NSColor.secondaryLabelColor)];
    else switch (_page) {
        case General: sections = [self generalPage]; break;
        case Appearance: sections = [self appearancePage]; break;
        case Clipboard: sections = [self clipboardPage]; break;
        case Emoji: sections = [self emojiPage]; break;
        case Extensions: sections = [self extensionsPage]; break;
        case AskAI: sections = [self aiPage]; break;
    }
    NSStackView *stack = vertical(sections, 22);
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    _detail.subviews = @[stack];
    NSLayoutConstraint *width = [stack.widthAnchor constraintEqualToAnchor:_detail.widthAnchor constant:-44];
    width.priority = NSLayoutPriorityDefaultHigh;
    width.active = YES;
    for (NSView *item in sections) [item.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
    [NSLayoutConstraint activateConstraints:@[
        [stack.topAnchor constraintEqualToAnchor:_detail.topAnchor constant:12],
        [stack.centerXAnchor constraintEqualToAnchor:_detail.centerXAnchor],
        [stack.widthAnchor constraintLessThanOrEqualToConstant:660],
        [stack.widthAnchor constraintLessThanOrEqualToAnchor:_detail.widthAnchor constant:-44],
        [stack.bottomAnchor constraintEqualToAnchor:_detail.bottomAnchor constant:-24]
    ]];
    [self recalculateKeyViewLoop];
}

- (void)buildSidebar:(NSView *)sidebar {
    _search = [[NSSearchField alloc] initWithFrame:NSZeroRect];
    _search.translatesAutoresizingMaskIntoConstraints = NO;
    _search.placeholderString = @"Search";
    _search.accessibilityLabel = @"Search settings";
    _search.delegate = self;
    _search.sendsSearchStringImmediately = YES;
    [sidebar addSubview:_search];
    NSScrollView *scroll = [NSScrollView new];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.drawsBackground = NO;
    scroll.automaticallyAdjustsContentInsets = NO;
    [sidebar addSubview:scroll];
    _list = [NSTableView new];
    _list.headerView = nil;
    _list.style = NSTableViewStyleSourceList;
    _list.backgroundColor = NSColor.clearColor;
    _list.rowHeight = 32;
    _list.allowsEmptySelection = NO;
    _list.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
    _list.dataSource = self;
    _list.delegate = self;
    _list.accessibilityLabel = @"Settings categories";
    NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:@"Page"];
    column.width = 140;
    _list.autoresizingMask = NSViewWidthSizable;
    [_list addTableColumn:column];
    scroll.documentView = _list;
    [NSLayoutConstraint activateConstraints:@[
        [_search.topAnchor constraintEqualToAnchor:sidebar.safeAreaLayoutGuide.topAnchor constant:8],
        [_search.leadingAnchor constraintEqualToAnchor:sidebar.leadingAnchor constant:14],
        [_search.trailingAnchor constraintEqualToAnchor:sidebar.trailingAnchor constant:-14],
        [scroll.topAnchor constraintEqualToAnchor:_search.bottomAnchor constant:10],
        [scroll.leadingAnchor constraintEqualToAnchor:sidebar.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:sidebar.trailingAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:sidebar.bottomAnchor]
    ]];
}

- (NSArray<NSToolbarItemIdentifier> *)toolbarDefaultItemIdentifiers:(NSToolbar *)toolbar {
    return @[NSToolbarToggleSidebarItemIdentifier, NSToolbarSidebarTrackingSeparatorItemIdentifier];
}
- (NSArray<NSToolbarItemIdentifier> *)toolbarAllowedItemIdentifiers:(NSToolbar *)toolbar {
    return [self toolbarDefaultItemIdentifiers:toolbar];
}

- (void)build {
    NSSplitViewController *split = [NSSplitViewController new];
    NSViewController *side = [NSViewController new], *main = [NSViewController new];
    side.view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 210, 500)];
    main.view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 550, 500)];
    NSSplitViewItem *sidebar = [NSSplitViewItem sidebarWithViewController:side];
    sidebar.minimumThickness = 188;
    sidebar.maximumThickness = 242;
    sidebar.preferredThicknessFraction = 0.28;
    NSSplitViewItem *content = [NSSplitViewItem splitViewItemWithViewController:main];
    content.minimumThickness = 510;
    [split addSplitViewItem:sidebar];
    [split addSplitViewItem:content];
    self.contentViewController = split;
    self.titlebarAppearsTransparent = YES;
    self.toolbarStyle = NSWindowToolbarStyleUnified;
    NSToolbar *toolbar = [[NSToolbar alloc] initWithIdentifier:@"CuebarSettings"];
    toolbar.delegate = self;
    toolbar.displayMode = NSToolbarDisplayModeIconOnly;
    self.toolbar = toolbar;
    toolbar.visible = YES;
    [self buildSidebar:side.view];
    NSScrollView *scroll = [NSScrollView new];
    scroll.drawsBackground = NO;
    scroll.hasVerticalScroller = YES;
    scroll.automaticallyAdjustsContentInsets = NO;
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    [main.view addSubview:scroll];
    _detail = [SettingsDocument new];
    _detail.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.documentView = _detail;
    [NSLayoutConstraint activateConstraints:@[
        [scroll.topAnchor constraintEqualToAnchor:main.view.safeAreaLayoutGuide.topAnchor],
        [scroll.leadingAnchor constraintEqualToAnchor:main.view.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:main.view.trailingAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:main.view.bottomAnchor],
        [_detail.widthAnchor constraintEqualToAnchor:scroll.contentView.widthAnchor]
    ]];
    [self filterPages];
    self.initialFirstResponder = _list;
}

@end

void bc_settings(uint32_t light, uint32_t glass, uint32_t history, uint32_t flags,
                 const uint8_t *codex, size_t clen, const uint8_t *claude, size_t alen) {
    @autoreleasepool {
        if (app.preferences.visible || app.preferences.miniaturized) { bringForward(app.preferences); return; }
        SettingsWindow *prefs = [[SettingsWindow alloc] initWithContentRect:NSMakeRect(0, 0, 780, 500)
            styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
                      NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView
            backing:NSBackingStoreBuffered defer:NO];
        prefs.releasedWhenClosed = NO;
        prefs.delegate = app;
        app.preferences = prefs;
        prefs.light = light;
        prefs.glass = glass;
        prefs.history = history;
        prefs.encrypted = (flags & 32) != 0;
        prefs.extensions = (flags & 256) != 0;
        prefs.flags = flags;
        prefs.codexModels = [[str(codex, clen) componentsSeparatedByString:@"\n"] mutableCopy];
        prefs.claudeModels = [[str(claude, alen) componentsSeparatedByString:@"\n"] mutableCopy];
        [prefs build];
        prefs.contentMinSize = NSMakeSize(710, 420);
        [prefs setContentSize:NSMakeSize(780, 500)];
        [prefs center];
        bringForward(prefs);
    }
}

void settingsKeysChanged(uint32_t keys) {
    if (![app.preferences isKindOfClass:SettingsWindow.class]) return;
    SettingsWindow *prefs = (SettingsWindow *)app.preferences;
    prefs.flags = (prefs.flags & ~(2u | 8u | 1u << 22)) | keys;
    if (prefs.visible) [prefs keysChanged];
}

void bc_emoji_settings(uint32_t tone, uint32_t frequent, const uint8_t *hotkey, size_t hlen, const uint8_t *note, size_t nlen,
                       uint32_t failed) {
    @autoreleasepool {
        emojiTone = tone;
        emojiFrequent = frequent;
        emojiHotkey = str(hotkey, hlen);
        emojiNote = str(note, nlen);
        emojiFailed = failed != 0;
        if ([app.preferences isKindOfClass:SettingsWindow.class] && app.preferences.visible) [(SettingsWindow *)app.preferences emojiChanged];
    }
}

BOOL settingsShortcutTaken(void) {
    if (![app.preferences isKindOfClass:SettingsWindow.class] || !app.preferences.keyWindow) return NO;
    id responder = app.preferences.firstResponder;
    if (![responder isKindOfClass:ShortcutRecorder.class] || ![(ShortcutRecorder *)responder recording]) return NO;
    [(ShortcutRecorder *)responder taken];
    return YES;
}

void settingsPermissionsChanged(void) {
    if (app.preferences.visible && [app.preferences isKindOfClass:SettingsWindow.class]) [(SettingsWindow *)app.preferences permissionsChanged];
}

void bc_extensions(const uint8_t *data, size_t len) {
    @autoreleasepool {
        NSArray *next = [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:data length:len] options:0 error:nil];
        if (![next isKindOfClass:NSArray.class] || [installed isEqual:next]) return;
        installed = next;
        SettingsWindow *prefs = (SettingsWindow *)app.preferences;
        if (prefs.visible) [prefs extensionsChanged];
    }
}
