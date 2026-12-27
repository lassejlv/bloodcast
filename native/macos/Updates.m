#import "Launcher.h"

// Release builds bundle Sparkle. It is loaded at runtime so source builds don't need it.
@protocol Schedule
@property BOOL automaticallyChecksForUpdates, automaticallyDownloadsUpdates;
@property(readonly) BOOL allowsAutomaticUpdates;
@end

@protocol Updater
- (instancetype)initWithStartingUpdater:(BOOL)start updaterDelegate:(id)updaterDelegate userDriverDelegate:(id)userDriverDelegate;
- (void)checkForUpdates:(id)sender;
@property(readonly) id<Schedule> updater;
@end

@interface UpdateReminder : NSObject
@property(readonly) BOOL supportsGentleScheduledUpdateReminders;
@end

static id<Updater> updater;
static UpdateReminder *reminder;

@implementation UpdateReminder
- (BOOL)supportsGentleScheduledUpdateReminders { return YES; }
- (BOOL)standardUserDriverShouldHandleShowingScheduledUpdate:(id)update andInImmediateFocus:(BOOL)focused { return focused; }
- (void)standardUserDriverWillHandleShowingUpdate:(BOOL)shown forUpdate:(id)update state:(id)state {
    if (!shown) app.availableVersion = [update valueForKey:@"displayVersionString"];
    showUpdateBadge();
}
- (void)standardUserDriverWillFinishUpdateSession {
    app.availableVersion = nil;
    showUpdateBadge();
}
@end

BOOL startUpdater(void) {
    NSString *path = [NSBundle.mainBundle.privateFrameworksPath stringByAppendingPathComponent:@"Sparkle.framework"];
    if (![[NSBundle bundleWithPath:path] load]) return NO;
    reminder = [UpdateReminder new];
    updater = [(id<Updater>)[NSClassFromString(@"SPUStandardUpdaterController") alloc] initWithStartingUpdater:YES updaterDelegate:nil userDriverDelegate:reminder];
    return updater != nil;
}

uint32_t updateHabits(void) {
    id<Schedule> schedule = updater.updater;
    if (!schedule) return 0;
    return (schedule.automaticallyChecksForUpdates ? 1 : 0) | (schedule.automaticallyDownloadsUpdates ? 2 : 0) |
           (schedule.allowsAutomaticUpdates ? 4 : 0);
}

void setUpdateHabit(uint32_t habit, BOOL on) {
    id<Schedule> schedule = updater.updater;
    if (habit == 1) schedule.automaticallyChecksForUpdates = on;
    if (habit == 2) schedule.automaticallyDownloadsUpdates = on;
}

uint32_t bc_update(void) {
    @autoreleasepool {
        if (!updater) return 0;
        [NSApp activate];
        [updater checkForUpdates:nil];
        return 1;
    }
}
