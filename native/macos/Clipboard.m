#import "Launcher.h"
#import "ConcealedCopy.h"

uint32_t bc_copy(const uint8_t *text, size_t len) {
    @autoreleasepool {
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        [pb clearContents];
        return [pb setString:str(text, len) forType:NSPasteboardTypeString];
    }
}

uint32_t bc_copy_rich(uint32_t kind, const uint8_t *data, size_t len);

/**
 * whether macOS lets cuebar control other apps right now
 *
 * accessibility access includes posting keys, and unlike AXIsProcessTrusted this asks macOS on every call,
 * so a change in system settings counts without a restart
 *
 * @returns 1 when allowed
 */
uint32_t bc_access(void) { return CGPreflightPostEventAccess(); }

uint32_t bc_paste(uint32_t kind, const uint8_t *data, size_t len) {
    @autoreleasepool {
        NSRunningApplication *target = app.shown ? app.previous : NSWorkspace.sharedWorkspace.frontmostApplication;
        if (!bc_access()) return 2;
        if (!target || target.terminated || !target.active || target.processIdentifier == NSProcessInfo.processInfo.processIdentifier) return 0;
        if (!(kind ? bc_copy_rich(kind, data, len) : bc_copy(data, len))) return 0;
        app.shown = NO;
        [app.window orderOut:nil];
        for (int i = 0; i < 2; i++) {
            CGEventRef e = CGEventCreateKeyboardEvent(NULL, kVK_ANSI_V, i == 0);
            if (!e) return 0;
            CGEventSetFlags(e, kCGEventFlagMaskCommand);
            CGEventPostToPid(target.processIdentifier, e);
            CFRelease(e);
        }
        return 1;
    }
}

static NSInteger seen = -1;

/**
 * paste a snippet into the app being typed in and put the clipboard back
 *
 * @param data utf-8 text
 * @param len text length
 *
 * @returns 1 when the paste was sent
 */
uint32_t bc_expand(const uint8_t *data, size_t len) {
    @autoreleasepool {
        NSRunningApplication *target = NSWorkspace.sharedWorkspace.frontmostApplication;
        if (!target || target.processIdentifier == NSProcessInfo.processInfo.processIdentifier || !bc_access()) return 0;
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        NSMutableArray *saved = [NSMutableArray new];
        for (NSPasteboardItem *item in pb.pasteboardItems) {
            NSPasteboardItem *copy = [NSPasteboardItem new];
            for (NSPasteboardType type in item.types) {
                NSData *bytes = [item dataForType:type];
                if (bytes) [copy setData:bytes forType:type];
            }
            [saved addObject:copy];
        }
        // transient keeps the snippet out of clipboard history, ours and other apps'
        NSPasteboardItem *snippet = [NSPasteboardItem new];
        [snippet setString:str(data, len) forType:NSPasteboardTypeString];
        [snippet setData:[NSData data] forType:@"org.nspasteboard.TransientType"];
        [pb clearContents];
        if (![pb writeObjects:@[snippet]]) return 0;
        NSInteger mine = pb.changeCount;
        for (int i = 0; i < 2; i++) {
            CGEventRef e = CGEventCreateKeyboardEvent(NULL, kVK_ANSI_V, i == 0);
            if (!e) return 0;
            CGEventSetFlags(e, kCGEventFlagMaskCommand);
            CGEventSetIntegerValueField(e, kCGEventSourceUserData, snippetMarker);
            CGEventPostToPid(target.processIdentifier, e);
            CFRelease(e);
        }
        // give the app time to read it, and leave the clipboard alone if something else copied meanwhile
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.4 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            if (pb.changeCount != mine) return;
            [pb clearContents];
            if (saved.count) [pb writeObjects:saved];
            seen = pb.changeCount;
        });
        return 1;
    }
}

static NSString *focusedSelection(pid_t process) {
    AXUIElementRef target = AXUIElementCreateApplication(process);
    AXUIElementSetMessagingTimeout(target, 0.4);
    CFTypeRef focus = NULL, text = NULL;
    if (AXUIElementCopyAttributeValue(target, kAXFocusedUIElementAttribute, &focus) == kAXErrorSuccess && focus)
        AXUIElementCopyAttributeValue((AXUIElementRef)focus, kAXSelectedTextAttribute, &text);
    if (focus) CFRelease(focus);
    CFRelease(target);
    id value = CFBridgingRelease(text);
    return [value isKindOfClass:NSString.class] ? value : nil;
}

// Browsers and Electron apps don't always report a selection, so copy it and put the clipboard back.
static NSString *copiedSelection(pid_t process) {
    NSPasteboard *pb = NSPasteboard.generalPasteboard;
    NSMutableArray *kept = [NSMutableArray new];
    for (NSPasteboardItem *item in pb.pasteboardItems) {
        NSPasteboardItem *copy = [NSPasteboardItem new];
        for (NSPasteboardType type in item.types) {
            NSData *data = [item dataForType:type];
            if (data) [copy setData:data forType:type];
        }
        [kept addObject:copy];
    }
    NSInteger before = pb.changeCount;
    for (int i = 0; i < 2; i++) {
        CGEventRef e = CGEventCreateKeyboardEvent(NULL, kVK_ANSI_C, i == 0);
        if (!e) return nil;
        CGEventSetFlags(e, kCGEventFlagMaskCommand);
        CGEventPostToPid(process, e);
        CFRelease(e);
    }
    for (int i = 0; i < 40 && pb.changeCount == before; i++) usleep(10000);
    if (pb.changeCount == before) return nil;
    NSString *text = [pb.types containsObject:NSPasteboardTypeFileURL] ? nil : [pb stringForType:NSPasteboardTypeString];
    [pb clearContents];
    if (kept.count) [pb writeObjects:kept];
    seen = pb.changeCount;
    return text;
}

uint32_t bc_selection(uint8_t *out, size_t cap) {
    @autoreleasepool {
        if (!AXIsProcessTrusted()) return 0;
        NSRunningApplication *target = app.shown ? app.previous : NSWorkspace.sharedWorkspace.frontmostApplication;
        if (!target || target.terminated || target.processIdentifier == NSProcessInfo.processInfo.processIdentifier) return 0;
        NSString *text = focusedSelection(target.processIdentifier);
        if (!text.length && bc_access()) text = copiedSelection(target.processIdentifier);
        NSData *data = [text dataUsingEncoding:NSUTF8StringEncoding];
        if (!data.length || data.length > cap) return 0;
        [data getBytes:out length:data.length];
        return (uint32_t)data.length;
    }
}

uint32_t bc_clipboard(uint8_t *text, size_t cap) {
    @autoreleasepool {
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        for (NSString *type in @[@"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType", @"org.nspasteboard.AutoGeneratedType"])
            if ([pb.types containsObject:type]) return 0;
        NSData *data = [[pb stringForType:NSPasteboardTypeString] dataUsingEncoding:NSUTF8StringEncoding];
        if (data.length > cap) return 0;
        [data getBytes:text length:data.length];
        return (uint32_t)data.length;
    }
}

uint32_t bc_copied(void) {
    @autoreleasepool {
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        NSInteger change = pb.changeCount;
        if (change == seen) return 0;
        // Let bc_rich consume file and image changes. Plain text can reuse
        // the input buffer and still passes the privacy checks in bc_clipboard.
        if ([pb availableTypeFromArray:@[NSPasteboardTypeFileURL, NSPasteboardTypePNG, NSPasteboardTypeTIFF]]) return 1;
        seen = change;
        return 2;
    }
}

uint32_t bc_rich(uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        if (pb.changeCount == seen) return 1;
        seen = pb.changeCount;
        for (NSString *type in @[@"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType", @"org.nspasteboard.AutoGeneratedType"])
            if ([pb.types containsObject:type]) return 2;
        NSData *data;
        uint32_t kind;
        if ([pb.types containsObject:NSPasteboardTypeFileURL]) {
            NSArray *files = [pb readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
            NSMutableArray *paths = [NSMutableArray new];
            for (NSURL *file in files) {
                if (!file.path || [file.path containsString:@"\n"]) return 2;
                [paths addObject:file.path];
            }
            data = [[paths componentsJoinedByString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];
            kind = 4;
        } else if ([pb.types containsObject:NSPasteboardTypePNG] || [pb.types containsObject:NSPasteboardTypeTIFF]) {
            data = [pb dataForType:NSPasteboardTypePNG];
            if (!data) {
                NSData *tiff = [pb dataForType:NSPasteboardTypeTIFF];
                if (!tiff || tiff.length > 32000000) return 2;
                NSBitmapImageRep *rep = [NSBitmapImageRep imageRepWithData:tiff];
                if (rep.pixelsWide * (double)rep.pixelsHigh > 16000000) return 2;
                data = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            }
            kind = 3;
        } else return 0;
        if (!data.length || data.length > cap) return 2;
        [data getBytes:out length:data.length];
        return kind | ((uint32_t)data.length << 8);
    }
}

// Nothing when one of them is missing.
static NSArray<NSURL *> *fileURLs(const uint8_t *data, size_t len) {
    NSMutableArray *files = [NSMutableArray new];
    for (NSString *path in [str(data,len) componentsSeparatedByString:@"\n"]) {
        if (!path.isAbsolutePath || ![NSFileManager.defaultManager fileExistsAtPath:path]) return nil;
        [files addObject:[NSURL fileURLWithPath:path]];
    }
    return files;
}

uint32_t bc_copy_rich(uint32_t kind, const uint8_t *data, size_t len) {
    @autoreleasepool {
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        if (kind == 3) {
            [pb clearContents];
            return [pb setData:[NSData dataWithBytes:data length:len] forType:NSPasteboardTypePNG];
        }
        NSArray *files = kind == 4 ? fileURLs(data, len) : nil;
        if (!files) return 0;
        [pb clearContents];
        return [pb writeObjects:files];
    }
}

uint32_t bc_copy_concealed(uint32_t kind, const uint8_t *data, size_t len) {
    @autoreleasepool {
        NSArray *writers = kind == 4 ? fileURLs(data, len) : kind ? nil : @[str(data, len)];
        return writers && copyConcealed(NSPasteboard.generalPasteboard, writers);
    }
}

uint32_t bc_frontmost(uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSRunningApplication *target = app.shown ? app.previous : NSWorkspace.sharedWorkspace.frontmostApplication;
        if (!target || target.terminated || target.processIdentifier == NSProcessInfo.processInfo.processIdentifier) return 0;
        NSArray *fields = @[target.localizedName ?: @"", target.bundleURL.path ?: target.executableURL.path ?: @"", target.bundleIdentifier ?: @"", @""];
        NSData *data = [[fields componentsJoinedByString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];
        if (data.length > cap) return 0;
        [data getBytes:out length:data.length];
        return (uint32_t)data.length;
    }
}
