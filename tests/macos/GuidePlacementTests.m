#import "../../native/macos/GuidePlacement.h"
#include <assert.h>

int main(void) {
    NSRect area = NSMakeRect(0, 60, 1512, 890);
    NSSize size = NSMakeSize(372, 80);
    // below a window with room under it, centred on it
    assert(NSEqualPoints(guideOrigin(NSMakeRect(400, 300, 720, 600), area, size), NSMakePoint(574, 208)));
    // kept on screen when the window hangs off the edge
    assert(guideOrigin(NSMakeRect(-500, 300, 720, 600), area, size).x == 12);
    assert(guideOrigin(NSMakeRect(1300, 300, 720, 600), area, size).x == 1512 - 12 - 372);
    // beside a window that reaches the bottom, on whichever side has room
    assert(NSEqualPoints(guideOrigin(NSMakeRect(200, 60, 720, 890), area, size), NSMakePoint(932, 72)));
    assert(NSEqualPoints(guideOrigin(NSMakeRect(700, 60, 720, 890), area, size), NSMakePoint(316, 72)));
    // on the lower edge of a window that fills the screen
    assert(NSEqualPoints(guideOrigin(area, area, size), NSMakePoint(570, 84)));
    // on a display to the left and below the main one
    NSRect other = NSMakeRect(-1920, -400, 1920, 1055);
    assert(NSEqualPoints(guideOrigin(NSMakeRect(-1500, 0, 720, 500), other, size), NSMakePoint(-1326, -92)));
    // never outside the usable part of the screen
    for (CGFloat x = -2500; x < 1500; x += 97)
        for (CGFloat y = -900; y < 900; y += 89) {
            NSRect guide = {guideOrigin(NSMakeRect(x, y, 720, 600), other, size), size};
            assert(NSContainsRect(other, guide));
        }
}
