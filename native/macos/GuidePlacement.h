#import <Foundation/Foundation.h>

static const CGFloat guideGap = 12;

static inline CGFloat keptWithin(CGFloat value, CGFloat low, CGFloat high) { return MAX(low, MIN(value, high)); }

// Where the permission guide goes next to the System Settings window: below it, else beside it, and on its lower
// edge when it fills the screen. `area` is the usable part of the screen that holds most of the window.
static inline NSPoint guideOrigin(NSRect window, NSRect area, NSSize size) {
    CGFloat right = NSMaxX(area) - guideGap - size.width, top = NSMaxY(area) - guideGap - size.height;
    CGFloat x = keptWithin(round(NSMidX(window) - size.width / 2), NSMinX(area) + guideGap, right);
    CGFloat below = NSMinY(window) - guideGap - size.height;
    if (below >= NSMinY(area)) return NSMakePoint(x, MIN(below, top));
    CGFloat y = keptWithin(NSMinY(window), NSMinY(area) + guideGap, top);
    if (NSMaxX(window) + guideGap <= right) return NSMakePoint(MAX(NSMaxX(window), NSMinX(area)) + guideGap, y);
    if (NSMinX(window) - guideGap - size.width >= NSMinX(area) + guideGap)
        return NSMakePoint(MIN(NSMinX(window) - guideGap - size.width, right), y);
    return NSMakePoint(x, y + guideGap);
}
