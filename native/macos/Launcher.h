#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <QuartzCore/QuartzCore.h>
#import <ApplicationServices/ApplicationServices.h>
#import <ImageIO/ImageIO.h>

static const CGFloat panelWidth = 750, panelHeight = 475, compactHeight = 52, panelRadius = 26;
static const CGFloat cardHeight = 107, cardInset = 16, cardGap = 6;
static const CGFloat listHeight = 424, footerInset = 52, pillHeight = 36, pillMargin = 8;

@interface HoverButton : NSButton
@property(nonatomic) BOOL hovering;
@property CGFloat restingShade;
@end

@interface EmojiGrid : NSView
- (void)load:(NSData *)data;
- (void)select:(NSInteger)index;
@end

@interface FooterPill : NSView
@property(readonly) NSView *content;
- (void)useGlass:(BOOL)glass;
@end

@interface Panel : NSPanel
@end

@interface LookChoice : NSButton
@property(nonatomic) BOOL chosen;
@property BOOL light;
@end

// A nonactivating panel like the launcher, so it takes the keyboard even when macOS keeps another app active.
@interface Preferences : NSPanel
@property uint32_t destination;
@property NSButton *save;
@end

@interface Highlight : NSTableRowView
- (void)enableHover;
@property CALayer *hover;
@property(nonatomic) BOOL hovering;
@property BOOL card;
@end

@interface Results : NSTableView
@property(weak) Highlight *hovered;
@end

@interface Controller : NSObject <NSWindowDelegate, NSApplicationDelegate, NSTextFieldDelegate, NSTableViewDelegate, NSTableViewDataSource>
@property Panel *window;
@property Preferences *preferences;
@property Preferences *editor, *welcome;
@property NSTextView *note;
@property BOOL accepted;
@property uint32_t layout;
@property NSView *preview;
@property NSImageView *thumbnail;
@property NSScrollView *tiles;
@property NSUInteger columns;
@property NSTextField *heading, *info;
@property NSTextView *reading;
@property NSView *body;
@property NSTextField *field, *status;
@property NSButton *primary, *actions, *back, *filter, *platform, *launcherMenu;
@property NSImageView *mark;
@property FooterPill *contextPill, *actionPill;
@property NSMutableDictionary<NSNumber *, NSString *> *avatars;
@property NSMutableDictionary<NSNumber *, NSArray<NSString *> *> *cards;
@property Results *table;
@property NSScrollView *scroll, *detail;
@property NSView *skeleton;
@property NSScrollView *emojiScroll;
@property EmojiGrid *emoji;
@property NSTextView *text;
@property NSMutableArray *rows, *nextRows;
@property NSMutableArray<NSNumber *> *positions;
@property NSCache *icons;
@property NSMenu *menu;
@property BOOL updating, glass, shown, compact;
@property uint32_t depth;
@property BOOL updates;
@property NSString *availableVersion;
@property NSView *updateBadge;
@property NSInteger direction;
@property NSRunningApplication *previous;
@property NSMutableArray *events;
@property NSMutableArray<NSArray *> *targets;
@property BOOL confirming, recording;
- (void)replaceRows:(NSMutableArray *)rows;
- (NSTextField *)searchField:(Class)kind;
- (void)button:(id)sender;
- (void)showMenuFrom:(NSButton *)button;
- (void)material:(BOOL)glass;
@end

API_AVAILABLE(macos(26.0))
@interface GlassMenu : NSPanel
- (void)present:(NSMenu *)menu from:(NSButton *)anchor;
@end

@interface MarkdownView : NSTextView
@property(copy) void (^resized)(void);
+ (instancetype)viewWithWidth:(CGFloat)width;
- (void)show:(NSArray *)nodes after:(MarkdownView *)previous;
- (CGFloat)contentHeight;
@end

extern Controller *app;
NSString *str(const uint8_t *p, size_t n);
void emit(uint32_t code);
BOOL reduceMotion(void);
void arrive(NSView *view, CGFloat dx, CGFloat dy, CFTimeInterval duration);
void shade(NSView *view, CALayer *layer, CGFloat strength);
void trackRow(NSEvent *event);
NSTextField *label(NSString *value, NSRect frame, CGFloat size, NSFontWeight weight, NSColor *color);
NSImage *glyph(NSString *name, CGFloat size);
NSColor *ink(CGFloat alpha);
NSColor *subdued(void);
NSAttributedString *attachment(NSImage *image, CGFloat offset);
NSMutableAttributedString *caption(NSString *name, BOOL muted);
NSImage *icon(NSString *path, uint32_t rgb);
NSImage *avatar(NSString *path);
NSView *answerCard(NSArray<NSString *> *card, CGFloat width);
BOOL heardShortcut(void);
void leaveGuide(void);

typedef NS_ENUM(NSInteger, Permission) { PermissionAccess, PermissionAutomation, PermissionLogin };
typedef NS_ENUM(NSInteger, AutomationAccess) { AutomationUnasked, AutomationAllowed, AutomationBlocked };
BOOL accessAllowed(void);
void readAutomation(void (^done)(AutomationAccess access));
// Opens the permission's page in System Settings with a small guide next to it.
void openPermissionGuide(Permission permission);
void closePermissionGuide(void);
void watchPermissions(void);
void permissionsChanged(void);
void settingsPermissionsChanged(void);
void welcomePermissionsChanged(void);

void showSkeleton(BOOL loading);
void showUpdateBadge(void);
BOOL startUpdater(void);
uint32_t bc_update(void);
// bit 1 checks for updates automatically, bit 2 installs them and bit 4 allows installing
uint32_t updateHabits(void);
void setUpdateHabit(uint32_t habit, BOOL on);
// whether accessibility access is on right now, and the guide to its page in system settings
uint32_t bc_access(void);
void bc_ask_access(void);
void settingsKeysChanged(uint32_t keys);
// tells a shortcut being recorded in settings that cuebar already uses the keys, and whether one was
BOOL settingsShortcutTaken(void);
// capability bits for the launcher shortcut, 2 when there is one, 8 for ⌃ ⌥ space and 1 << 22 for ⌘ space
uint32_t launchKeys(void);
void dissolve(NSView *view, CGFloat band);
extern const int64_t snippetMarker;
NSString *snippetMatch(NSString *text, BOOL start, NSDictionary<NSString *, NSString *> *table);
void stopSnippets(void);
NSScreen *pointerScreen(void);
void bringForward(NSWindow *window);
void placeToast(void);
void keepColors(NSWindow *window);

NSColor *viewColor(id value);
BOOL isSymbol(NSDictionary *source);
void loadPicture(NSDictionary *source, CGFloat side, void (^done)(NSImage *));
// Plays an animated picture that loadPicture has loaded, until `show` returns NO.
void playPicture(NSDictionary *source, CGFloat side, BOOL (^show)(CGImageRef frame));
NSImage *tinted(NSImage *image, NSColor *color);
NSImageView *pictureView(NSDictionary *source, NSRect frame, NSColor *plain);
void openLink(id link);

BOOL extensionIs(NSString *kind);
NSArray<NSDictionary *> *extensionActions(void);
NSDictionary *extensionChoice(NSUInteger index);
void describeAction(NSMenuItem *item, NSDictionary *action);
void describeImage(NSMenuItem *item, NSDictionary *image, NSColor *tint);
BOOL extensionShortcut(NSEvent *event);
BOOL scrollExtension(NSEvent *event);
NSView *extensionRow(NSUInteger index, CGFloat width);
NSString *sectionSubtitle(NSString *title);
void prepareExtension(void);
void selectExtension(NSUInteger index);
void layoutExtension(NSUInteger selected, BOOL waiting);

NSView *extensionForm(void);
void showForm(NSArray *fields);
BOOL formVisible(void);
void focusInput(void);
