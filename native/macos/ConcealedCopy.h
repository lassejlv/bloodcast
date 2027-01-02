#import <AppKit/AppKit.h>

/**
 * put something on a pasteboard that no clipboard history should keep
 *
 * both marks come from nspasteboard.org. some histories show concealed entries as dots and only skip transient ones
 *
 * @param pb pasteboard to replace
 * @param writers what to put there, as strings or file urls
 *
 * @returns whether it was written
 */
static inline BOOL copyConcealed(NSPasteboard *pb, NSArray *writers) {
    NSMutableArray<NSPasteboardItem *> *items = [NSMutableArray new];
    for (id writer in writers) {
        NSPasteboardItem *item = [NSPasteboardItem new];
        BOOL file = [writer isKindOfClass:NSURL.class];
        [item setString:file ? [writer absoluteString] : writer forType:file ? NSPasteboardTypeFileURL : NSPasteboardTypeString];
        for (NSString *mark in @[@"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType"])
            [item setData:[NSData data] forType:mark];
        [items addObject:item];
    }
    [pb clearContents];
    return items.count && [pb writeObjects:items];
}
