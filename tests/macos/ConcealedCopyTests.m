#import "../../native/macos/ConcealedCopy.h"

// A pasteboard of its own, so running this leaves the real clipboard alone.
int main(void) {
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard pasteboardWithUniqueName];
        [pb setString:@"before" forType:NSPasteboardTypeString];
        NSURL *file = [NSURL fileURLWithPath:@"/usr/bin/true"];
        for (id writer in @[@"hunter2", file]) {
            if (!copyConcealed(pb, @[writer])) return 1;
            for (NSString *mark in @[@"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType"])
                if (![pb.types containsObject:mark]) return 2;
            if (writer == file) {
                NSArray *files = [pb readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
                if (![files isEqual:@[file]]) return 3;
            } else if (![[pb stringForType:NSPasteboardTypeString] isEqual:writer]) return 4;
        }
        if (copyConcealed(pb, @[])) return 5;
        [pb releaseGlobally];
    }
    return 0;
}
