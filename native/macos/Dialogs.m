#import "Launcher.h"

static Preferences *auxiliary(NSString *title, CGFloat w, CGFloat h) {
    Preferences *window = [[Preferences alloc] initWithContentRect:NSMakeRect(0, 0, w, h)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
        backing:NSBackingStoreBuffered defer:NO];
    window.title = title;
    window.releasedWhenClosed = NO;
    window.delegate = app;
    app.accepted = NO;
    return window;
}

// macOS may refuse to activate the app, so the window comes forward and takes the keyboard without it.
void bringForward(NSWindow *window) {
    if (window.miniaturized) [window deminiaturize:nil];
    [NSApp activate];
    [window orderFrontRegardless];
    [window makeKeyWindow];
}

void bc_front(void) {
    @autoreleasepool {
        for (NSWindow *window in @[app.editor ?: NSNull.null, app.welcome ?: NSNull.null, app.preferences ?: NSNull.null]) {
            if ([window isKindOfClass:NSWindow.class] && (window.visible || window.miniaturized)) { bringForward(window); return; }
        }
    }
}

static void present(Preferences *window) {
    [window center];
    bringForward(window);
}

uint32_t bc_confirm(const uint8_t *title, size_t tl, const uint8_t *message, size_t ml, const uint8_t *verb, size_t vl,
                    const uint8_t *no, size_t nl, const uint8_t *picture, size_t pl, uint32_t flags) {
    @autoreleasepool {
        BOOL destructive = flags & 1, remember = flags & 2;
        app.confirming = YES;
        NSWindow *before = NSApp.keyWindow;
        NSAlert *alert = [NSAlert new];
        alert.messageText = str(title, tl);
        alert.informativeText = str(message, ml);
        NSButton *accept = [alert addButtonWithTitle:str(verb, vl)];
        NSButton *cancel = [alert addButtonWithTitle:str(no, nl)];
        cancel.keyEquivalent = @"\e";
        if (destructive) {
            accept.hasDestructiveAction = YES;
            accept.keyEquivalent = @"";
        }
        if (remember) {
            alert.showsSuppressionButton = YES;
            alert.suppressionButton.title = @"Don’t ask again";
        }
        NSDictionary *source = pl ? [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:picture length:pl] options:0 error:nil] : nil;
        if ([source isKindOfClass:NSDictionary.class]) {
            NSColor *tint = viewColor(source[@"tint"]) ?: (isSymbol(source) ? NSColor.labelColor : nil);
            loadPicture(source, 48, ^(NSImage *image) { if (image) alert.icon = tinted(image, tint); });
        }
        [NSApp activate];
        alert.window.level = NSModalPanelWindowLevel;
        uint32_t accepted = [alert runModal] == NSAlertFirstButtonReturn;
        if (remember && alert.suppressionButton.state == NSControlStateValueOn) accepted |= 2;
        if (app.shown) [app.window makeKeyAndOrderFront:nil];
        else if (before.visible) [before makeKeyWindow];
        app.confirming = NO;
        return accepted;
    }
}

void bc_editor(const uint8_t *content, size_t len, uint32_t fresh) {
    @autoreleasepool {
        NSArray *names = @[@"Edit Note", @"New Note", @"Edit Snippet", @"New Snippet", @"Edit Quicklink", @"New Quicklink", @"Edit AI Command", @"New AI Command"];
        Preferences *window = auxiliary(names[MIN(fresh,7)], 604, 394);
        app.editor = window;
        window.styleMask |= NSWindowStyleMaskResizable;
        window.contentMinSize = NSMakeSize(476, 256);
        NSView *body = window.contentView;
        NSScrollView *area = [NSTextView scrollableTextView];
        area.frame = NSMakeRect(0, 54, 604, 340);
        area.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        area.borderType = NSNoBorder;
        NSTextView *text = (NSTextView *)area.documentView;
        app.note = text;
        text.richText = NO;
        text.allowsUndo = YES;
        text.automaticQuoteSubstitutionEnabled = NO;
        text.automaticDashSubstitutionEnabled = NO;
        text.textContainerInset = NSMakeSize(18, 18);
        text.font = [NSFont systemFontOfSize:15];
        text.string = str(content, len);
        [text setAccessibilityLabel:fresh < 2 ? @"Note text" : fresh >= 6 ? @"Name, keyword and prompt" : @"Name, keyword and template"];
        [body addSubview:area];
        NSString *guide = fresh < 2 ? @"The first line is the title." :
            fresh >= 6 ? @"Name and keyword first, then your prompt. {selection} is the selected text." : @"Name and keyword first, then your template.";
        NSTextField *hint = label(guide, NSMakeRect(18, 17, 375, 18), 12, NSFontWeightRegular, NSColor.secondaryLabelColor);
        [body addSubview:hint];
        NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:window action:@selector(performClose:)];
        NSButton *save = [NSButton buttonWithTitle:fresh < 2 ? @"Save Note" : @"Save" target:app action:@selector(saveNote:)];
        cancel.frame = NSMakeRect(397, 10, 90, 32);
        save.frame = NSMakeRect(490, 10, 102, 32);
        cancel.autoresizingMask = save.autoresizingMask = NSViewMinXMargin;
        save.keyEquivalent = @"s";
        save.keyEquivalentModifierMask = NSEventModifierFlagCommand;
        window.save = save;
        [body addSubview:save];
        [body addSubview:cancel];
        [window makeFirstResponder:text];
        [text setSelectedRange:NSMakeRange(text.string.length, 0)];
        present(window);
    }
}
