#import "Launcher.h"

static const CGFloat labelWidth = 190, controlWidth = 380, controlLeft = 206;

@interface FormDocument : NSView
@end
@implementation FormDocument
- (BOOL)isFlipped { return YES; }
@end

@interface FormText : NSTextView
@property NSString *hint;
@end
@implementation FormText
- (void)drawRect:(NSRect)dirty {
    [super drawRect:dirty];
    if (!self.string.length) [_hint drawAtPoint:NSMakePoint(7, 4) withAttributes:@{NSFontAttributeName:self.font, NSForegroundColorAttributeName:NSColor.placeholderTextColor}];
}
@end

@interface FormView : NSScrollView <NSTextFieldDelegate, NSTextViewDelegate>
@property NSArray<NSDictionary *> *fields;
@property NSMutableDictionary<NSString *, NSView *> *controls;
@property NSMutableDictionary<NSString *, NSNumber *> *revisions;
@property NSMutableDictionary<NSString *, NSTextField *> *notes;
@property NSView *first;
// How often each field has asked for the keyboard, as far as it got it.
@property NSMutableDictionary<NSString *, NSNumber *> *asked;
@end

@implementation FormView
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.drawsBackground = NO;
        self.hasVerticalScroller = YES;
        self.autohidesScrollers = YES;
        self.scrollerStyle = NSScrollerStyleOverlay;
        self.wantsLayer = YES;
        self.automaticallyAdjustsContentInsets = NO;
        self.contentInsets = NSEdgeInsetsMake(0, 0, footerInset, 0);
        self.documentView = [FormDocument new];
        _revisions = [NSMutableDictionary new];
        _asked = [NSMutableDictionary new];
        dissolve(self, footerInset + 8);
    }
    return self;
}
- (void)send:(NSString *)event field:(NSString *)name value:(id)value {
    if (!name) return;
    NSMutableDictionary *message = [@{@"op":@"field", @"id":name, @"event":event} mutableCopy];
    if ([event isEqual:@"change"]) {
        _revisions[name] = @(_revisions[name].integerValue + 1);
        message[@"value"] = value ?: NSNull.null;
    }
    message[@"revision"] = _revisions[name] ?: @0;
    NSData *data = [NSJSONSerialization dataWithJSONObject:message options:0 error:nil];
    [app.events addObject:@[@47, [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding]]];
}
- (NSDictionary *)field:(NSString *)name {
    for (NSDictionary *field in _fields) if ([field[@"id"] isEqual:name]) return field;
    return nil;
}
- (void)controlTextDidBeginEditing:(NSNotification *)note { [self send:@"focus" field:[note.object identifier] value:nil]; }
- (void)controlTextDidChange:(NSNotification *)note { [self send:@"change" field:[note.object identifier] value:[note.object stringValue]]; }
- (void)controlTextDidEndEditing:(NSNotification *)note { [self send:@"blur" field:[note.object identifier] value:nil]; }
- (void)textDidBeginEditing:(NSNotification *)note { [self send:@"focus" field:[note.object identifier] value:nil]; }
- (void)textDidChange:(NSNotification *)note { [self send:@"change" field:[note.object identifier] value:[[note.object string] copy]]; }
- (void)textDidEndEditing:(NSNotification *)note { [self send:@"blur" field:[note.object identifier] value:nil]; }
- (BOOL)textView:(NSTextView *)text doCommandBySelector:(SEL)command {
    if (command == @selector(insertTab:)) { [self.window selectNextKeyView:nil]; return YES; }
    if (command == @selector(insertBacktab:)) { [self.window selectPreviousKeyView:nil]; return YES; }
    return NO;
}
- (void)toggled:(NSButton *)sender { [self send:@"change" field:sender.identifier value:@(sender.state == NSControlStateValueOn)]; }
- (void)picked:(NSPopUpButton *)sender {
    NSArray *options = [self field:sender.identifier][@"options"];
    NSInteger index = sender.indexOfSelectedItem;
    if (index >= 0 && index < (NSInteger)options.count) [self send:@"change" field:sender.identifier value:options[index][@"value"]];
}
- (void)tagged:(NSMenuItem *)sender {
    NSPopUpButton *button = sender.representedObject;
    sender.state = sender.state == NSControlStateValueOn ? NSControlStateValueOff : NSControlStateValueOn;
    NSArray *options = [self field:button.identifier][@"options"];
    NSMutableArray *chosen = [NSMutableArray new];
    for (NSUInteger i = 0; i < options.count; i++)
        if ([button itemAtIndex:i + 1].state == NSControlStateValueOn) [chosen addObject:options[i][@"value"]];
    [self nameTags:button chosen:chosen options:options];
    [self send:@"change" field:button.identifier value:chosen];
}
- (void)nameTags:(NSPopUpButton *)button chosen:(NSArray *)chosen options:(NSArray *)options {
    NSMutableArray *names = [NSMutableArray new];
    for (NSDictionary *option in options) if ([chosen containsObject:option[@"value"]]) [names addObject:option[@"title"] ?: @""];
    [button itemAtIndex:0].title = names.count ? [names componentsJoinedByString:@", "] : [self field:button.identifier][@"placeholder"] ?: @"None";
    [button synchronizeTitleAndSelectedItem];
}
static NSISO8601DateFormatter *dates(void) {
    static NSISO8601DateFormatter *formatter;
    if (!formatter) {
        formatter = [NSISO8601DateFormatter new];
        formatter.formatOptions = NSISO8601DateFormatWithInternetDateTime | NSISO8601DateFormatWithFractionalSeconds;
    }
    return formatter;
}
static NSDate *dateFrom(id value) { return [value isKindOfClass:NSString.class] ? [dates() dateFromString:value] : nil; }
- (void)dated:(NSDatePicker *)sender { [self send:@"change" field:sender.identifier value:[dates() stringFromDate:sender.dateValue]]; }
- (void)dateSet:(NSButton *)sender {
    NSDatePicker *picker = (NSDatePicker *)sender.superview.subviews.firstObject;
    BOOL adding = picker.hidden;
    if (adding) picker.dateValue = NSDate.date;
    [self showDate:sender.superview value:adding ? picker.dateValue : nil];
    [self send:@"change" field:picker.identifier value:adding ? [dates() stringFromDate:picker.dateValue] : nil];
}
- (void)showDate:(NSView *)row value:(NSDate *)date {
    NSDatePicker *picker = (NSDatePicker *)row.subviews.firstObject;
    NSButton *button = (NSButton *)row.subviews.lastObject;
    if (date) picker.dateValue = date;
    picker.hidden = !date;
    button.title = date ? @"Clear" : @"Choose Date…";
    [button sizeToFit];
    [button setFrameOrigin:NSMakePoint(date ? NSMaxX(picker.frame) + 8 : -4, 0)];
}
- (void)chooseFiles:(NSButton *)sender {
    NSDictionary *field = [self field:sender.identifier];
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = [field[@"files"] boolValue];
    panel.canChooseDirectories = [field[@"folders"] boolValue];
    panel.allowsMultipleSelection = [field[@"multiple"] boolValue];
    panel.showsHiddenFiles = [field[@"hidden"] boolValue];
    app.confirming = YES;
    [NSApp activate];
    BOOL chosen = [panel runModal] == NSModalResponseOK;
    [app.window makeKeyAndOrderFront:nil];
    app.confirming = NO;
    if (!chosen) return;
    NSArray *paths = [panel.URLs valueForKey:@"path"];
    [self showFiles:sender.superview value:paths];
    [self send:@"change" field:sender.identifier value:paths];
}
- (void)showFiles:(NSView *)row value:(NSArray *)paths {
    NSTextField *line = (NSTextField *)row.subviews.lastObject;
    line.stringValue = paths.count ? [[paths valueForKey:@"lastPathComponent"] componentsJoinedByString:@", "] : @"No selection";
    line.toolTip = [paths componentsJoinedByString:@"\n"];
}

- (NSView *)control:(NSDictionary *)field height:(CGFloat *)height {
    NSString *type = field[@"kind"], *name = field[@"id"];
    *height = 26;
    if ([type isEqual:@"area"]) {
        *height = 92;
        NSScrollView *box = [FormText scrollableTextView];
        box.borderType = NSBezelBorder;
        box.scrollerStyle = NSScrollerStyleOverlay;
        box.autohidesScrollers = YES;
        FormText *text = box.documentView;
        text.hint = field[@"placeholder"];
        text.identifier = name;
        text.font = [NSFont systemFontOfSize:13];
        text.richText = NO;
        text.allowsUndo = YES;
        text.delegate = self;
        text.textContainerInset = NSMakeSize(2, 4);
        return box;
    }
    if ([type isEqual:@"check"]) {
        NSButton *box = [NSButton checkboxWithTitle:field[@"label"] ?: @"" target:self action:@selector(toggled:)];
        box.identifier = name;
        return box;
    }
    if ([type isEqual:@"choice"] || [type isEqual:@"tags"]) {
        BOOL tags = [type isEqual:@"tags"];
        NSPopUpButton *button = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:tags];
        button.identifier = name;
        button.target = self;
        button.action = tags ? NULL : @selector(picked:);
        if (tags) [button.menu addItemWithTitle:@"" action:NULL keyEquivalent:@""];
        for (NSDictionary *option in field[@"options"]) {
            NSMenuItem *item = [button.menu addItemWithTitle:option[@"title"] ?: @"" action:tags ? @selector(tagged:) : NULL keyEquivalent:@""];
            if (tags) { item.target = self; item.representedObject = button; }
            if (option[@"image"]) describeImage(item, option[@"image"], nil);
        }
        return button;
    }
    if ([type isEqual:@"date"]) {
        NSView *row = [NSView new];
        NSDatePicker *picker = [NSDatePicker new];
        picker.identifier = name;
        picker.datePickerStyle = NSDatePickerStyleTextFieldAndStepper;
        picker.datePickerElements = NSDatePickerElementFlagYearMonthDay | ([field[@"type"] isEqual:@"date"] ? 0 : NSDatePickerElementFlagHourMinute);
        picker.minDate = dateFrom(field[@"min"]);
        picker.maxDate = dateFrom(field[@"max"]);
        picker.dateValue = NSDate.date;
        picker.target = self;
        picker.action = @selector(dated:);
        [picker sizeToFit];
        NSButton *button = [NSButton buttonWithTitle:@"" target:self action:@selector(dateSet:)];
        row.subviews = @[picker, button];
        return row;
    }
    if ([type isEqual:@"files"]) {
        NSView *row = [NSView new];
        NSButton *button = [NSButton buttonWithTitle:@"Choose…" target:self action:@selector(chooseFiles:)];
        button.identifier = name;
        [button setFrameOrigin:NSMakePoint(-4, 0)];
        NSTextField *line = label(@"", NSMakeRect(NSWidth(button.frame) + 6, 5, controlWidth - NSWidth(button.frame) - 6, 17), 12, NSFontWeightRegular, subdued());
        line.lineBreakMode = NSLineBreakByTruncatingMiddle;
        row.subviews = @[button, line];
        return row;
    }
    NSTextField *text = [type isEqual:@"password"] ? [NSSecureTextField new] : [NSTextField new];
    text.identifier = name;
    text.delegate = self;
    text.font = [NSFont systemFontOfSize:13];
    text.bezelStyle = NSTextFieldRoundedBezel;
    text.placeholderString = field[@"placeholder"];
    text.usesSingleLineMode = YES;
    text.cell.scrollable = YES;
    return text;
}

- (void)fill:(NSDictionary *)field {
    NSString *type = field[@"kind"], *name = field[@"id"];
    NSView *control = _controls[name];
    if (!control || [field[@"revision"] integerValue] < _revisions[name].integerValue) return;
    id value = field[@"value"];
    if (value == NSNull.null) value = nil;
    if ([type isEqual:@"text"]) {
        NSString *text = [value description] ?: @"";
        if (![[(NSTextField *)control stringValue] isEqual:text]) [(NSTextField *)control setStringValue:text];
    } else if ([type isEqual:@"password"]) {
        NSTextField *text = (NSTextField *)control;
        BOOL filled = [field[@"filled"] boolValue];
        if (!filled && text.stringValue.length) text.stringValue = @"";
        text.placeholderString = filled ? @"••••••••" : field[@"placeholder"];
    } else if ([type isEqual:@"area"]) {
        NSTextView *text = ((NSScrollView *)control).documentView;
        NSString *next = [value description] ?: @"";
        if (![text.string isEqual:next]) text.string = next;
    } else if ([type isEqual:@"check"]) [(NSButton *)control setState:[value boolValue] ? NSControlStateValueOn : NSControlStateValueOff];
    else if ([type isEqual:@"choice"]) {
        NSUInteger index = [[field[@"options"] valueForKey:@"value"] indexOfObject:value ?: @""];
        [(NSPopUpButton *)control selectItemAtIndex:index == NSNotFound ? -1 : (NSInteger)index];
    } else if ([type isEqual:@"tags"]) {
        NSArray *options = field[@"options"];
        for (NSUInteger i = 0; i < options.count; i++)
            [(NSPopUpButton *)control itemAtIndex:i + 1].state = [value containsObject:options[i][@"value"]] ? NSControlStateValueOn : NSControlStateValueOff;
        [self nameTags:(NSPopUpButton *)control chosen:value options:options];
    } else if ([type isEqual:@"date"]) [self showDate:control value:dateFrom(value)];
    else if ([type isEqual:@"files"]) [self showFiles:control value:value];
}

static NSArray *shape(NSArray<NSDictionary *> *fields) {
    NSMutableArray *parts = [NSMutableArray new];
    for (NSDictionary *field in fields)
        [parts addObject:@[field[@"kind"] ?: @"", field[@"id"] ?: @"", field[@"title"] ?: @"", field[@"text"] ?: @"", field[@"label"] ?: @"",
                           field[@"options"] ?: @[], field[@"placeholder"] ?: @"", field[@"info"] ?: @"", @([field[@"error"] length] > 0)]];
    return parts;
}

static NSView *inputOf(NSDictionary *field, NSView *control) {
    NSString *type = field[@"kind"];
    if ([type isEqual:@"area"]) return ((NSScrollView *)control).documentView;
    return [type isEqual:@"date"] || [type isEqual:@"files"] ? control.subviews.firstObject : control;
}

- (void)build:(BOOL)fresh {
    NSMutableDictionary *kept = [NSMutableDictionary new];
    NSResponder *active = self.window.firstResponder;
    NSString *focused = [active isKindOfClass:NSTextView.class] && ((NSTextView *)active).fieldEditor ? [(NSView *)((NSTextView *)active).delegate identifier] :
        [active isKindOfClass:NSView.class] ? [(NSView *)active identifier] : nil;
    NSRange range = [active isKindOfClass:NSTextView.class] ? [(NSTextView *)active selectedRange] : NSMakeRange(0, 0);
    NSMutableDictionary<NSString *, NSString *> *typed = [NSMutableDictionary new];
    for (NSString *name in _controls)
        if ([_controls[name] isKindOfClass:NSSecureTextField.class] && !fresh) typed[name] = [(NSTextField *)_controls[name] stringValue];
    NSView *page = self.documentView;
    page.subviews = @[];
    _controls = [NSMutableDictionary new];
    _notes = [NSMutableDictionary new];
    _first = nil;
    NSView *preferred, *last;
    CGFloat y = 14;
    for (NSDictionary *field in _fields) {
        NSString *type = field[@"kind"], *name = field[@"id"];
        if ([type isEqual:@"separator"]) {
            NSBox *rule = [[NSBox alloc] initWithFrame:NSMakeRect(40, y + 6, panelWidth - 80, 1)];
            rule.boxType = NSBoxSeparator;
            [page addSubview:rule];
            y += 22;
            continue;
        }
        NSTextField *title = label(field[@"title"] ?: @"", NSMakeRect(8, y + 5, labelWidth, 17), 13, NSFontWeightRegular, subdued());
        title.alignment = NSTextAlignmentRight;
        [page addSubview:title];
        if (![field[@"id"] length] || [type isEqual:@"link"]) {
            NSTextField *text = [NSTextField wrappingLabelWithString:field[@"text"] ?: @""];
            text.font = [NSFont systemFontOfSize:13];
            text.textColor = NSColor.labelColor;
            CGFloat height = ceil([text.cell cellSizeForBounds:NSMakeRect(0, 0, controlWidth, 600)].height);
            text.frame = NSMakeRect(controlLeft, y + 5, controlWidth, height);
            [page addSubview:text];
            y += height + 16;
            continue;
        }
        CGFloat height;
        NSView *control = [self control:field height:&height];
        control.frame = NSMakeRect(controlLeft, y, controlWidth, height);
        if ([type isEqual:@"password"]) [(NSTextField *)control setStringValue:typed[name] ?: @""];
        kept[name] = control;
        [page addSubview:control];
        y += height;
        NSString *error = field[@"error"], *info = field[@"info"];
        if (error.length || info.length) {
            NSTextField *note = [NSTextField wrappingLabelWithString:error.length ? error : info];
            note.font = [NSFont systemFontOfSize:11];
            note.textColor = error.length ? NSColor.systemRedColor : subdued();
            CGFloat tall = ceil([note.cell cellSizeForBounds:NSMakeRect(0, 0, controlWidth, 200)].height);
            note.frame = NSMakeRect(controlLeft + 2, y + 3, controlWidth, tall);
            [page addSubview:note];
            _notes[name] = note;
            y += tall + 3;
        }
        y += 12;
        NSView *target = inputOf(field, control);
        target.accessibilityLabel = field[@"title"] ?: field[@"label"];
        if (!_first) _first = target;
        if ([field[@"focus"] boolValue]) preferred = target;
        if ([name isEqual:focused]) last = target;
    }
    _controls = kept;
    if (preferred) _first = preferred;
    page.frame = NSMakeRect(0, 0, panelWidth, MAX(y + 8, NSHeight(self.bounds) - footerInset));
    for (NSDictionary *field in _fields) [self fill:field];
    [self.window recalculateKeyViewLoop];
    [self.window makeFirstResponder:last ?: _first];
    if (!last) return;
    NSText *editor = [last isKindOfClass:NSTextView.class] ? (NSText *)last : [(NSControl *)last respondsToSelector:@selector(currentEditor)] ? [(NSControl *)last currentEditor] : nil;
    if (editor && NSMaxRange(range) <= editor.string.length) editor.selectedRange = range;
}

// Moves the keyboard to the field that the extension asked for since the last time.
- (void)follow {
    for (NSDictionary *field in _fields) {
        NSString *name = field[@"id"];
        NSInteger count = [field[@"focused"] integerValue];
        if (!name || count <= _asked[name].integerValue) continue;
        _asked[name] = @(count);
        NSView *input = inputOf(field, _controls[name]);
        if (!input) continue;
        [input scrollRectToVisible:input.bounds];
        [self.window makeFirstResponder:input];
    }
}

- (void)show:(NSArray<NSDictionary *> *)fields {
    BOOL fresh = self.hidden, same = !fresh && [shape(_fields) isEqual:shape(fields)];
    if (fresh) {
        [_revisions removeAllObjects];
        [_asked removeAllObjects];
    }
    _fields = fields;
    self.hidden = NO;
    if (!same) [self build:fresh];
    else for (NSDictionary *field in fields) {
        [self fill:field];
        if ([field[@"error"] length]) _notes[field[@"id"]].stringValue = field[@"error"];
    }
    [self follow];
}
@end

static FormView *form;

NSView *extensionForm(void) {
    if (!form) form = [[FormView alloc] initWithFrame:NSMakeRect(0, 0, panelWidth, listHeight)];
    return form;
}

void showForm(NSArray *fields) {
    if (fields) { [form show:fields]; return; }
    if (!form || form.hidden) return;
    form.hidden = YES;
    form.fields = nil;
    for (NSView *control in form.controls.allValues)
        if ([control isKindOfClass:NSSecureTextField.class]) [(NSTextField *)control setStringValue:@""];
}

BOOL formVisible(void) { return form && !form.hidden; }

void focusInput(void) {
    if (formVisible()) {
        NSResponder *active = app.window.firstResponder;
        if (active == app.window) [app.window makeFirstResponder:form.first];
        return;
    }
    [app.window makeFirstResponder:app.field.hidden ? nil : app.field];
}
