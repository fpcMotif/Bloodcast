// The settings window, made of the controls macOS has for it: a sidebar, grouped rows, a table, switches,
// pop-up buttons and search fields. `form` in settings.blood says what it shows, line by line, and this file
// only shows it. What the user does is queued as a key and a value until `bloodcast_form_event` asks for it.
#import "shared.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

static const CGFloat kSide = 212, kMargin = 20, kInset = 12, kWidest = 620;

@interface BloodcastSettings : NSObject <NSWindowDelegate, NSToolbarDelegate, NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate>
@property(nonatomic) NSWindow *window;
@property(nonatomic) NSTableView *side, *table;
@property(nonatomic) NSSearchField *find, *find_target;
@property(nonatomic) NSPopUpButton *shown;
@property(nonatomic) NSScrollView *scroll, *grid;
@property(nonatomic) NSView *content, *head;
@property(nonatomic) NSToolbarItemGroup *ways;
@property(nonatomic) NSTextField *note, *none;
@property(nonatomic) NSUInteger notes;
@property(nonatomic) NSView *note_box;
@property(nonatomic) NSArray<NSArray<NSString *> *> *pages, *rows;
@property(nonatomic) NSMutableDictionary<NSString *, NSView *> *controls;
@property(nonatomic) NSMutableDictionary<NSString *, NSTextField *> *subs;
@property(nonatomic, copy) NSString *shape, *shown_note, *recording, *where, *last;
@property(nonatomic) BOOL filling, fresh;
@end

static BloodcastSettings *g_settings;

static NSMutableArray<NSString *> *g_events;
static void tell(NSString *key, NSString *value) {
    // A file dialog can outlast the window.
    if (!g_settings) return;
    // The control shows what the user did already. If Bloodcast decides otherwise it has to be put back, even
    // when `form` says the same as before.
    g_settings.last = nil;
    if (!g_events) g_events = [NSMutableArray array];
    [g_events addObject:[NSString stringWithFormat:@"%@\t%@", key, [value stringByReplacingOccurrencesOfString:@"\t" withString:@" "]]];
    bloodcast_wake_loop();
}

static NSString *field(NSArray<NSString *> *line, NSUInteger i) { return i < line.count ? line[i] : @""; }

static NSTextField *label(NSString *text, CGFloat size, NSFontWeight weight, NSColor *color) {
    NSTextField *t = [NSTextField labelWithString:text];
    t.font = [NSFont systemFontOfSize:size weight:weight];
    t.textColor = color;
    t.translatesAutoresizingMaskIntoConstraints = NO;
    t.lineBreakMode = NSLineBreakByTruncatingTail;
    [t setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    return t;
}

// Text that breaks into as many lines as it needs.
static NSTextField *paragraph(NSString *text, CGFloat size, NSColor *color) {
    NSTextField *t = label(text, size, NSFontWeightRegular, color);
    t.lineBreakMode = NSLineBreakByWordWrapping;
    t.maximumNumberOfLines = 0;
    t.cell.wraps = YES;
    return t;
}

static BOOL is_plain(unichar c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

static void announce(NSWindow *w, NSString *text) {
    NSAccessibilityPostNotificationWithUserInfo(w, NSAccessibilityAnnouncementRequestedNotification,
        @{NSAccessibilityAnnouncementKey: text, NSAccessibilityPriorityKey: @(NSAccessibilityPriorityHigh)});
}

// A shortcut that is recorded anew by a click. While it records, every key is its own and not the menus'.
@interface BloodcastKeys : NSButton
@property(nonatomic, copy) NSString *target_, *caps;
@property(nonatomic) BOOL recording, brand;
@end
@implementation BloodcastKeys
- (instancetype)initWithTarget:(NSString *)target {
    if (!(self = [super initWithFrame:NSZeroRect])) return nil;
    self.target_ = target;
    self.bezelStyle = NSBezelStylePush;
    self.target = self;
    self.action = @selector(press:);
    self.translatesAutoresizingMaskIntoConstraints = NO;
    return self;
}
- (void)press:(id)sender {
    (void)sender;
    if (self.recording) tell(@"stop", @""); else tell([@"record:" stringByAppendingString:self.target_], @"");
}
- (void)show:(NSString *)caps recording:(BOOL)on name:(NSString *)name {
    self.caps = caps;
    BOOL was = self.recording;
    self.recording = on;
    BOOL lit = self.brand && !on, empty = !on && !caps.length;
    self.bezelColor = lit ? [NSColor colorWithSRGBRed:0.784 green:0.082 blue:0.184 alpha:1] : on ? NSColor.controlAccentColor : nil;
    NSColor *ink = lit || on ? NSColor.whiteColor : empty ? NSColor.secondaryLabelColor : NSColor.controlTextColor;
    self.attributedTitle = [[NSAttributedString alloc] initWithString:on ? @"Type a Shortcut" : empty ? @"Record" : caps
        attributes:@{NSForegroundColorAttributeName: ink, NSFontAttributeName: [NSFont systemFontOfSize:NSFont.systemFontSize]}];
    self.accessibilityLabel = [NSString stringWithFormat:@"Shortcut for %@", name];
    self.accessibilityValue = on ? @"Recording, type a shortcut" : empty ? @"None" : caps;
    if (on && !was) [self.window makeFirstResponder:self];
}
- (BOOL)acceptsFirstResponder { return self.recording || super.acceptsFirstResponder; }
- (BOOL)resignFirstResponder {
    if (self.recording) tell(@"stop", @"");
    return [super resignFirstResponder];
}
- (void)take:(NSEvent *)e {
    NSEventModifierFlags f = e.modifierFlags;
    int mods = (f & NSEventModifierFlagCommand ? 1 : 0) | (f & NSEventModifierFlagShift ? 2 : 0) | (f & NSEventModifierFlagOption ? 4 : 0) | (f & NSEventModifierFlagControl ? 8 : 0);
    NSString *base = [e charactersByApplyingModifiers:0].lowercaseString;
    if (!base.length) base = e.charactersIgnoringModifiers.lowercaseString;
    unichar ch = base.length ? [base characterAtIndex:0] : 0;
    // A Cyrillic or Greek layout types Latin letters with Command, and a French one digits with Shift.
    if (ch > 32 && ch != 127 && !(ch >= 0xF700 && ch <= 0xF8FF) && !is_plain(ch)) {
        NSEventModifierFlags with[] = {NSEventModifierFlagCommand, NSEventModifierFlagShift};
        for (int i = 0; i < 2; i++) {
            NSString *other = [e charactersByApplyingModifiers:with[i]].lowercaseString;
            if (other.length == 1 && is_plain([other characterAtIndex:0])) { ch = [other characterAtIndex:0]; break; }
        }
    }
    if (ch == 27) tell(@"stop", @"");
    else if (ch == 127 && mods == 0 && self.target_.length) tell(@"clear_keys", @"");
    else tell(@"chord", [NSString stringWithFormat:@"%d %d", mods, ch]);
}
- (void)keyDown:(NSEvent *)e {
    if (!self.recording) { [super keyDown:e]; return; }
    if (!e.isARepeat) [self take:e];
}
- (BOOL)performKeyEquivalent:(NSEvent *)e {
    if (!self.recording || e.type != NSEventTypeKeyDown) return [super performKeyEquivalent:e];
    if (!e.isARepeat) [self take:e];
    return YES;
}
@end

// Rows on one surface, as in System Settings.
@interface BloodcastCard : NSView
@end
@implementation BloodcastCard
- (BOOL)wantsUpdateLayer { return YES; }
- (void)updateLayer {
    self.layer.backgroundColor = NSColor.quaternarySystemFillColor.CGColor;
    self.layer.cornerRadius = 12;
    self.layer.cornerCurve = kCACornerCurveContinuous;
}
@end

// A page starts at its top.
@interface BloodcastPage : NSView
@end
@implementation BloodcastPage
- (BOOL)isFlipped { return YES; }
@end

@interface BloodcastSettingsWindow : NSWindow
@end
@implementation BloodcastSettingsWindow
// Esc leaves, as it always did, unless a field or a recording has a use for it.
- (void)cancelOperation:(id)sender { (void)sender; [self performClose:nil]; }
- (BOOL)performKeyEquivalent:(NSEvent *)e {
    if ([super performKeyEquivalent:e]) return YES;
    if ((e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagShift | NSEventModifierFlagOption | NSEventModifierFlagControl)) != NSEventModifierFlagCommand) return NO;
    NSString *k = e.charactersIgnoringModifiers;
    unichar c = k.length ? [k characterAtIndex:0] : 0;
    if (c >= '1' && c <= '6') tell([NSString stringWithFormat:@"page:%d", c - '1'], @"");
    else if (c == '[') tell(@"back", @"");
    else if (c == ']') tell(@"forward", @"");
    else if (c == 'r') tell(@"reload", @"");
    else if (c == 'f') {
        BloodcastSettings *s = (BloodcastSettings *)self.delegate;
        [self makeFirstResponder:s.grid.hidden ? s.find : s.find_target];
    } else return NO;
    return YES;
}
@end

@implementation BloodcastSettings

- (void)build {
    NSWindow *w = [[BloodcastSettingsWindow alloc] initWithContentRect:NSMakeRect(0, 0, 780, 560)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView
        backing:NSBackingStoreBuffered defer:YES];
    self.window = w;
    w.releasedWhenClosed = NO;
    w.title = @"Bloodcast Settings";
    w.delegate = self;
    w.toolbarStyle = NSWindowToolbarStyleUnified;
    w.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace | NSWindowCollectionBehaviorFullScreenNone;
    w.contentMinSize = NSMakeSize(700, 420);
    w.restorable = NO;

    NSSplitViewController *split = [NSSplitViewController new];
    NSViewController *left = [NSViewController new], *right = [NSViewController new];
    left.view = [self sidebar];
    right.view = [self page];
    NSSplitViewItem *side = [NSSplitViewItem sidebarWithViewController:left];
    side.minimumThickness = side.maximumThickness = kSide;
    side.canCollapse = NO;
    [split addSplitViewItem:side];
    [split addSplitViewItem:[NSSplitViewItem contentListWithViewController:right]];
    w.contentViewController = split;

    NSToolbar *bar = [[NSToolbar alloc] initWithIdentifier:@"BloodcastSettings"];
    bar.delegate = self;
    bar.displayMode = NSToolbarDisplayModeIconOnly;
    bar.allowsUserCustomization = NO;
    w.toolbar = bar;
    [w setContentSize:NSMakeSize(780, 560)];
    w.initialFirstResponder = self.side;
    // Pages come and go, and Tab has to find the controls of each.
    w.autorecalculatesKeyViewLoop = YES;
    self.controls = [NSMutableDictionary dictionary];
    self.subs = [NSMutableDictionary dictionary];
}

- (NSView *)sidebar {
    NSView *v = [NSView new];
    self.find = [NSSearchField new];
    self.find.placeholderString = @"Search";
    self.find.delegate = self;
    self.find.translatesAutoresizingMaskIntoConstraints = NO;
    self.find.accessibilityLabel = @"Search settings";
    self.side = [NSTableView new];
    self.side.style = NSTableViewStyleSourceList;
    self.side.headerView = nil;
    self.side.rowSizeStyle = NSTableViewRowSizeStyleCustom;
    self.side.rowHeight = 30;
    self.side.dataSource = self;
    self.side.delegate = self;
    self.side.allowsEmptySelection = YES;
    self.side.accessibilityLabel = @"Pages";
    [self.side addTableColumn:[[NSTableColumn alloc] initWithIdentifier:@"page"]];
    NSScrollView *list = [NSScrollView new];
    list.documentView = self.side;
    list.drawsBackground = NO;
    list.translatesAutoresizingMaskIntoConstraints = NO;
    [v addSubview:self.find];
    [v addSubview:list];
    NSLayoutGuide *safe = v.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [self.find.topAnchor constraintEqualToAnchor:safe.topAnchor constant:4],
        [self.find.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:12],
        [self.find.trailingAnchor constraintEqualToAnchor:v.trailingAnchor constant:-12],
        [list.topAnchor constraintEqualToAnchor:self.find.bottomAnchor constant:8],
        [list.leadingAnchor constraintEqualToAnchor:v.leadingAnchor],
        [list.trailingAnchor constraintEqualToAnchor:v.trailingAnchor],
        [list.bottomAnchor constraintEqualToAnchor:v.bottomAnchor],
    ]];
    return v;
}

- (NSTableColumn *)column:(NSString *)name title:(NSString *)title width:(CGFloat)width widest:(CGFloat)most {
    NSTableColumn *c = [[NSTableColumn alloc] initWithIdentifier:name];
    c.title = title;
    c.width = width;
    c.minWidth = MIN(width, 90);
    c.maxWidth = most;
    return c;
}

- (NSView *)page {
    NSView *v = [NSView new];
    self.scroll = [NSScrollView new];
    self.scroll.hasVerticalScroller = YES;
    self.scroll.autohidesScrollers = YES;
    self.scroll.drawsBackground = NO;
    self.scroll.translatesAutoresizingMaskIntoConstraints = NO;

    // The Shortcuts page: a table, with what narrows it above.
    self.head = [NSView new];
    self.head.translatesAutoresizingMaskIntoConstraints = NO;
    self.find_target = [NSSearchField new];
    self.find_target.placeholderString = @"Find an app, command or action";
    self.find_target.accessibilityLabel = self.find_target.placeholderString;
    self.find_target.delegate = self;
    self.find_target.translatesAutoresizingMaskIntoConstraints = NO;
    self.shown = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    self.shown.target = self;
    self.shown.action = @selector(narrow:);
    self.shown.accessibilityLabel = @"Show";
    self.shown.translatesAutoresizingMaskIntoConstraints = NO;
    [self.shown setContentHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self.head addSubview:self.find_target];
    [self.head addSubview:self.shown];

    self.table = [NSTableView new];
    self.table.style = NSTableViewStyleInset;
    self.table.rowHeight = 36;
    self.table.usesAlternatingRowBackgroundColors = NO;
    self.table.selectionHighlightStyle = NSTableViewSelectionHighlightStyleNone;
    self.table.columnAutoresizingStyle = NSTableViewFirstColumnOnlyAutoresizingStyle;
    self.table.allowsColumnReordering = NO;
    self.table.backgroundColor = NSColor.clearColor;
    self.table.gridStyleMask = NSTableViewSolidHorizontalGridLineMask;
    self.table.dataSource = self;
    self.table.delegate = self;
    self.table.accessibilityLabel = @"Aliases and shortcuts";
    [self.table addTableColumn:[self column:@"name" title:@"Name" width:210 widest:900]];
    [self.table addTableColumn:[self column:@"alias" title:@"Alias" width:96 widest:160]];
    [self.table addTableColumn:[self column:@"keys" title:@"Shortcut" width:136 widest:160]];
    self.grid = [NSScrollView new];
    self.grid.documentView = self.table;
    self.grid.hasVerticalScroller = YES;
    self.grid.autohidesScrollers = YES;
    self.grid.drawsBackground = NO;
    self.grid.translatesAutoresizingMaskIntoConstraints = NO;

    self.none = label(@"", 13, NSFontWeightRegular, NSColor.secondaryLabelColor);
    self.none.hidden = YES;

    // What came of the last change floats over the page, so that nothing under the pointer moves.
    self.note_box = [NSVisualEffectView new];
    NSVisualEffectView *back = (NSVisualEffectView *)self.note_box;
    back.material = NSVisualEffectMaterialHUDWindow;
    back.blendingMode = NSVisualEffectBlendingModeWithinWindow;
    back.state = NSVisualEffectStateActive;
    back.wantsLayer = YES;
    back.layer.cornerRadius = 15;
    back.layer.masksToBounds = YES;
    back.translatesAutoresizingMaskIntoConstraints = NO;
    back.hidden = YES;
    // A warning says what to do about it, which can take two lines.
    self.note = paragraph(@"", 12, NSColor.labelColor);
    self.note.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    [back addSubview:self.note];

    for (NSView *x in @[self.scroll, self.head, self.grid, self.none, back]) [v addSubview:x];
    NSLayoutGuide *safe = v.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [self.scroll.topAnchor constraintEqualToAnchor:v.topAnchor],
        [self.scroll.leadingAnchor constraintEqualToAnchor:v.leadingAnchor],
        [self.scroll.trailingAnchor constraintEqualToAnchor:v.trailingAnchor],
        [self.scroll.bottomAnchor constraintEqualToAnchor:v.bottomAnchor],
        [self.head.topAnchor constraintEqualToAnchor:safe.topAnchor],
        [self.head.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:kMargin],
        [self.head.trailingAnchor constraintEqualToAnchor:v.trailingAnchor constant:-kMargin],
        [self.head.heightAnchor constraintEqualToConstant:40],
        [self.find_target.leadingAnchor constraintEqualToAnchor:self.head.leadingAnchor],
        [self.find_target.centerYAnchor constraintEqualToAnchor:self.head.centerYAnchor],
        [self.shown.leadingAnchor constraintEqualToAnchor:self.find_target.trailingAnchor constant:10],
        [self.shown.trailingAnchor constraintEqualToAnchor:self.head.trailingAnchor],
        [self.shown.centerYAnchor constraintEqualToAnchor:self.head.centerYAnchor],
        [self.grid.topAnchor constraintEqualToAnchor:self.head.bottomAnchor constant:4],
        [self.grid.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:kMargin - 10],
        [self.grid.trailingAnchor constraintEqualToAnchor:v.trailingAnchor constant:-(kMargin - 10)],
        [self.grid.bottomAnchor constraintEqualToAnchor:v.bottomAnchor],
        [back.centerXAnchor constraintEqualToAnchor:v.centerXAnchor],
        [back.bottomAnchor constraintEqualToAnchor:v.bottomAnchor constant:-16],
        [self.none.centerXAnchor constraintEqualToAnchor:self.grid.centerXAnchor],
        [self.none.topAnchor constraintEqualToAnchor:self.grid.topAnchor constant:90],
        [self.none.widthAnchor constraintLessThanOrEqualToAnchor:self.grid.widthAnchor constant:-2 * kMargin],
        [back.widthAnchor constraintLessThanOrEqualToAnchor:v.widthAnchor constant:-40],
        [self.note.leadingAnchor constraintEqualToAnchor:back.leadingAnchor constant:14],
        [self.note.trailingAnchor constraintEqualToAnchor:back.trailingAnchor constant:-14],
        [self.note.topAnchor constraintEqualToAnchor:back.topAnchor constant:7],
        [self.note.bottomAnchor constraintEqualToAnchor:back.bottomAnchor constant:-7],
    ]];
    return v;
}

#pragma mark Toolbar

- (NSArray<NSToolbarItemIdentifier> *)toolbarDefaultItemIdentifiers:(NSToolbar *)bar { (void)bar; return @[NSToolbarSidebarTrackingSeparatorItemIdentifier, @"ways"]; }
- (NSArray<NSToolbarItemIdentifier> *)toolbarAllowedItemIdentifiers:(NSToolbar *)bar { return [self toolbarDefaultItemIdentifiers:bar]; }
- (NSToolbarItem *)toolbar:(NSToolbar *)bar itemForItemIdentifier:(NSToolbarItemIdentifier)name willBeInsertedIntoToolbar:(BOOL)now {
    (void)bar; (void)now;
    if (![name isEqualToString:@"ways"]) return nil;
    NSImage *back = [NSImage imageWithSystemSymbolName:@"chevron.backward" accessibilityDescription:@"Back"], *on = [NSImage imageWithSystemSymbolName:@"chevron.forward" accessibilityDescription:@"Forward"];
    self.ways = [NSToolbarItemGroup groupWithItemIdentifier:name images:@[back, on] selectionMode:NSToolbarItemGroupSelectionModeMomentary labels:@[@"Back", @"Forward"] target:self action:@selector(go:)];
    self.ways.navigational = YES;
    self.ways.autovalidates = NO;
    for (NSToolbarItem *i in self.ways.subitems) i.autovalidates = NO;
    return self.ways;
}
- (void)go:(NSToolbarItemGroup *)ways { tell(ways.selectedIndex == 0 ? @"back" : @"forward", @""); }

#pragma mark What the user does

- (void)flip:(NSSwitch *)s { tell(s.identifier, s.state == NSControlStateValueOn ? @"1" : @"0"); }
- (void)push:(NSButton *)b { tell(b.identifier, @""); }
- (void)choose:(NSPopUpButton *)p { tell(p.identifier, p.selectedItem.representedObject ?: @""); }
- (void)narrow:(NSPopUpButton *)p { tell(@"shown", @(p.indexOfSelectedItem).stringValue); }
- (void)controlTextDidChange:(NSNotification *)n {
    if (n.object == self.find) tell(@"find", self.find.stringValue);
    if (n.object == self.find_target) tell(@"find_target", self.find_target.stringValue);
}
- (void)controlTextDidEndEditing:(NSNotification *)n {
    NSTextField *f = n.object;
    if (![f.identifier hasPrefix:@"alias:"]) return;
    NSString *was = [self row_of:[f.identifier substringFromIndex:6]][6];
    if (was && ![was isEqualToString:f.stringValue]) tell(f.identifier, f.stringValue);
}
- (BOOL)control:(NSControl *)c textView:(NSTextView *)t doCommandBySelector:(SEL)what {
    (void)t;
    if (what == @selector(cancelOperation:)) {
        // The first Esc empties a field or drops an edit, the next one closes the window.
        if ([c.identifier hasPrefix:@"alias:"]) { [c abortEditing]; [self.window makeFirstResponder:self.table]; return YES; }
        if (!c.stringValue.length) { [self.window performClose:nil]; return YES; }
        return NO;
    }
    // Down leaves the search for the pages.
    if (c == self.find && what == @selector(moveDown:)) { [self.window makeFirstResponder:self.side]; return YES; }
    return NO;
}
- (BOOL)windowShouldClose:(NSWindow *)w {
    [w makeFirstResponder:nil];
    tell(@"close", @"");
    return NO;
}
- (void)windowDidResignKey:(NSNotification *)n { (void)n; if (self.recording.length) tell(@"lost", @""); }
- (void)windowDidBecomeKey:(NSNotification *)n { (void)n; tell(@"look", @""); }

#pragma mark Tables

- (NSArray<NSString *> *)row_of:(NSString *)target {
    for (NSArray<NSString *> *r in self.rows) if ([field(r, 1) isEqualToString:target]) return r;
    return nil;
}
- (NSInteger)numberOfRowsInTableView:(NSTableView *)t { return (NSInteger)(t == self.side ? self.pages.count : self.rows.count); }
- (BOOL)tableView:(NSTableView *)t shouldSelectRow:(NSInteger)row { (void)row; return t == self.side; }
- (void)tableViewSelectionDidChange:(NSNotification *)n {
    if (n.object != self.side || self.filling || self.side.selectedRow < 0) return;
    tell([NSString stringWithFormat:@"page:%ld", (long)self.side.selectedRow], @"");
}

- (NSView *)side_cell:(NSArray<NSString *> *)p {
    NSTableCellView *c = [self.side makeViewWithIdentifier:@"page" owner:nil];
    if (!c) {
        c = [NSTableCellView new];
        c.identifier = @"page";
        NSImageView *i = [NSImageView new];
        i.translatesAutoresizingMaskIntoConstraints = NO;
        i.symbolConfiguration = [NSImageSymbolConfiguration configurationWithPointSize:14 weight:NSFontWeightRegular];
        NSTextField *t = label(@"", 13, NSFontWeightRegular, NSColor.labelColor);
        [c addSubview:i];
        [c addSubview:t];
        c.imageView = i;
        c.textField = t;
        [NSLayoutConstraint activateConstraints:@[
            [i.leadingAnchor constraintEqualToAnchor:c.leadingAnchor constant:4], [i.widthAnchor constraintEqualToConstant:20], [i.centerYAnchor constraintEqualToAnchor:c.centerYAnchor],
            [t.leadingAnchor constraintEqualToAnchor:i.trailingAnchor constant:8], [t.trailingAnchor constraintEqualToAnchor:c.trailingAnchor constant:-4], [t.centerYAnchor constraintEqualToAnchor:c.centerYAnchor],
        ]];
    }
    c.textField.stringValue = field(p, 1);
    c.imageView.image = [NSImage imageWithSystemSymbolName:field(p, 2) accessibilityDescription:nil];
    return c;
}

- (NSView *)name_cell:(NSArray<NSString *> *)r {
    NSTableCellView *c = [self.table makeViewWithIdentifier:@"name" owner:nil];
    if (!c) {
        c = [NSTableCellView new];
        c.identifier = @"name";
        NSImageView *i = [NSImageView new];
        i.translatesAutoresizingMaskIntoConstraints = NO;
        i.imageScaling = NSImageScaleProportionallyDown;
        i.contentTintColor = NSColor.secondaryLabelColor;
        NSTextField *t = label(@"", 13, NSFontWeightRegular, NSColor.labelColor), *k = label(@"", 11, NSFontWeightRegular, NSColor.secondaryLabelColor);
        k.tag = 2;
        NSStackView *words = [NSStackView stackViewWithViews:@[t, k]];
        words.orientation = NSUserInterfaceLayoutOrientationVertical;
        words.alignment = NSLayoutAttributeLeading;
        words.spacing = 0;
        words.translatesAutoresizingMaskIntoConstraints = NO;
        [c addSubview:i];
        [c addSubview:words];
        c.imageView = i;
        c.textField = t;
        [NSLayoutConstraint activateConstraints:@[
            [i.leadingAnchor constraintEqualToAnchor:c.leadingAnchor constant:2], [i.widthAnchor constraintEqualToConstant:24], [i.heightAnchor constraintEqualToConstant:24], [i.centerYAnchor constraintEqualToAnchor:c.centerYAnchor],
            [words.leadingAnchor constraintEqualToAnchor:i.trailingAnchor constant:8], [words.trailingAnchor constraintLessThanOrEqualToAnchor:c.trailingAnchor constant:-4], [words.centerYAnchor constraintEqualToAnchor:c.centerYAnchor],
        ]];
    }
    c.textField.stringValue = field(r, 2);
    NSTextField *kind = [c viewWithTag:2];
    kind.stringValue = field(r, 3);
    kind.textColor = [field(r, 4) isEqualToString:@"1"] ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
    NSString *icon = field(r, 5);
    if ([icon hasPrefix:@"/"]) {
        __weak NSTableCellView *cell = c;
        c.objectValue = icon;
        c.imageView.image = nil;
        bloodcast_file_icon(icon, 24, self.table.window.backingScaleFactor ?: 2.0, ^(NSImage *i) { if ([cell.objectValue isEqual:icon]) cell.imageView.image = i; });
    } else {
        c.objectValue = nil;
        NSImage *mark = icon.length ? bloodcast_icon_named(icon) : nil;
        mark.template = YES;
        mark.size = NSMakeSize(16, 16);
        c.imageView.image = mark;
    }
    return c;
}

- (NSView *)alias_cell:(NSArray<NSString *> *)r {
    NSTableCellView *c = [self.table makeViewWithIdentifier:@"alias" owner:nil];
    if (!c) {
        c = [NSTableCellView new];
        c.identifier = @"alias";
        NSTextField *t = [NSTextField textFieldWithString:@""];
        t.placeholderString = @"Add";
        t.bezelStyle = NSTextFieldRoundedBezel;
        t.delegate = self;
        t.translatesAutoresizingMaskIntoConstraints = NO;
        [c addSubview:t];
        c.textField = t;
        [NSLayoutConstraint activateConstraints:@[[t.leadingAnchor constraintEqualToAnchor:c.leadingAnchor], [t.trailingAnchor constraintEqualToAnchor:c.trailingAnchor constant:-4], [t.centerYAnchor constraintEqualToAnchor:c.centerYAnchor]]];
    }
    [self fill_alias:c with:r];
    return c;
}
- (void)fill_alias:(NSTableCellView *)c with:(NSArray<NSString *> *)r {
    NSTextField *t = c.textField;
    // What is being typed stays as it is.
    if (t.currentEditor && [t.identifier isEqualToString:[@"alias:" stringByAppendingString:field(r, 1)]]) return;
    t.identifier = [@"alias:" stringByAppendingString:field(r, 1)];
    t.stringValue = field(r, 6);
    t.accessibilityLabel = [NSString stringWithFormat:@"Alias for %@", field(r, 2)];
}

- (NSView *)keys_cell:(NSArray<NSString *> *)r {
    NSTableCellView *c = [self.table makeViewWithIdentifier:@"keys" owner:nil];
    BloodcastKeys *k = c.subviews.firstObject;
    if (!c) {
        c = [NSTableCellView new];
        c.identifier = @"keys";
        k = [[BloodcastKeys alloc] initWithTarget:@""];
        [c addSubview:k];
        [NSLayoutConstraint activateConstraints:@[[k.leadingAnchor constraintEqualToAnchor:c.leadingAnchor], [k.trailingAnchor constraintEqualToAnchor:c.trailingAnchor constant:-4], [k.centerYAnchor constraintEqualToAnchor:c.centerYAnchor]]];
    }
    [self fill_keys:k with:r];
    return c;
}
- (void)fill_keys:(BloodcastKeys *)k with:(NSArray<NSString *> *)r {
    if (![k.target_ isEqualToString:field(r, 1)]) k.recording = NO;
    k.target_ = field(r, 1);
    [k show:field(r, 7) recording:[self.recording isEqualToString:[@"1" stringByAppendingString:k.target_]] name:field(r, 2)];
    k.accessibilityHelp = field(r, 3);
}

- (NSView *)tableView:(NSTableView *)t viewForTableColumn:(NSTableColumn *)col row:(NSInteger)row {
    if (t == self.side) return [self side_cell:self.pages[(NSUInteger)row]];
    NSArray<NSString *> *r = self.rows[(NSUInteger)row];
    if ([col.identifier isEqualToString:@"alias"]) return [self alias_cell:r];
    if ([col.identifier isEqualToString:@"keys"]) return [self keys_cell:r];
    return [self name_cell:r];
}

- (void)fill_table:(NSArray<NSArray<NSString *> *> *)rows {
    BOOL same = rows.count == self.rows.count;
    for (NSUInteger i = 0; same && i < rows.count; i++) same = [field(rows[i], 1) isEqualToString:field(self.rows[i], 1)];
    self.rows = rows;
    if (!same) { [self.table reloadData]; return; }
    [self.table enumerateAvailableRowViewsUsingBlock:^(NSTableRowView *view, NSInteger row) {
        NSArray<NSString *> *r = self.rows[(NSUInteger)row];
        NSTableCellView *name = [view viewAtColumn:0], *alias = [view viewAtColumn:1], *keys = [view viewAtColumn:2];
        NSTextField *kind = [name viewWithTag:2];
        kind.stringValue = field(r, 3);
        kind.textColor = [field(r, 4) isEqualToString:@"1"] ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
        [self fill_alias:alias with:r];
        [self fill_keys:keys.subviews.firstObject with:r];
    }];
}

#pragma mark Rows

- (NSView *)control:(NSArray<NSString *> *)c name:(NSString *)name {
    NSString *kind = field(c, 1), *key = field(c, 2);
    NSControl *made;
    if ([kind isEqualToString:@"switch"]) {
        NSSwitch *s = [NSSwitch new];
        s.controlSize = NSControlSizeSmall;
        s.target = self;
        s.action = @selector(flip:);
        s.accessibilityLabel = name;
        made = s;
    } else if ([kind isEqualToString:@"choose"]) {
        NSPopUpButton *p = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
        for (NSUInteger i = 4; i + 1 < c.count; i += 2) {
            [p addItemWithTitle:c[i + 1]];
            p.lastItem.representedObject = c[i];
        }
        p.target = self;
        p.action = @selector(choose:);
        p.accessibilityLabel = name;
        made = p;
    } else if ([kind isEqualToString:@"keys"]) {
        BloodcastKeys *k = [[BloodcastKeys alloc] initWithTarget:key];
        k.brand = !key.length;
        [k.widthAnchor constraintGreaterThanOrEqualToConstant:84].active = YES;
        made = k;
    } else {
        NSButton *b = [NSButton buttonWithTitle:@"" target:self action:@selector(push:)];
        made = b;
    }
    made.identifier = key;
    made.translatesAutoresizingMaskIntoConstraints = NO;
    [made setContentHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    [made setContentCompressionResistancePriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    self.controls[[NSString stringWithFormat:@"%@:%@", kind, key]] = made;
    return made;
}

- (void)fill_control:(NSArray<NSString *> *)c name:(NSString *)name help:(NSString *)help {
    NSString *kind = field(c, 1), *key = field(c, 2);
    NSView *v = self.controls[[NSString stringWithFormat:@"%@:%@", kind, key]];
    v.accessibilityHelp = help;
    if ([kind isEqualToString:@"switch"]) {
        NSControlStateValue on = [field(c, 3) isEqualToString:@"1"] ? NSControlStateValueOn : NSControlStateValueOff;
        // On a page that just came nothing slides.
        NSSwitch *s = (NSSwitch *)v;
        if (s.state != on) { if (self.fresh) s.state = on; else s.animator.state = on; }
    } else if ([kind isEqualToString:@"choose"]) {
        NSPopUpButton *p = (NSPopUpButton *)v;
        [p selectItemAtIndex:[p indexOfItemWithRepresentedObject:field(c, 3)]];
    } else if ([kind isEqualToString:@"keys"]) {
        [(BloodcastKeys *)v show:field(c, 3) recording:[self.recording isEqualToString:[@"1" stringByAppendingString:key]] name:name];
    } else {
        NSButton *b = (NSButton *)v;
        b.title = field(c, 3);
        // Several rows have a button of the same name.
        b.accessibilityLabel = name.length ? [NSString stringWithFormat:@"%@, %@", b.title, name] : b.title;
        BOOL asks = [field(c, 4) isEqualToString:@"1"];
        if (asks && !b.hasDestructiveAction) announce(self.window, b.title);
        b.hasDestructiveAction = asks;
        if (asks)
            b.attributedTitle = [[NSAttributedString alloc] initWithString:b.title attributes:@{NSForegroundColorAttributeName: NSColor.systemRedColor, NSFontAttributeName: b.font}];
    }
}

- (NSView *)row:(NSArray<NSString *> *)r controls:(NSArray<NSArray<NSString *> *> *)controls {
    NSView *row = [NSView new];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    NSTextField *title = paragraph(field(r, 2), 13, NSColor.labelColor);
    NSMutableArray<NSView *> *words = [NSMutableArray arrayWithObject:title];
    if (field(r, 3).length) {
        NSTextField *sub = paragraph(field(r, 3), 11, NSColor.secondaryLabelColor);
        self.subs[field(r, 1)] = sub;
        [words addObject:sub];
    } else {
        self.subs[field(r, 1)] = title;
    }
    NSStackView *left = [NSStackView stackViewWithViews:words];
    left.orientation = NSUserInterfaceLayoutOrientationVertical;
    left.alignment = NSLayoutAttributeLeading;
    left.spacing = 2;
    left.translatesAutoresizingMaskIntoConstraints = NO;
    NSMutableArray<NSView *> *ends = [NSMutableArray array];
    for (NSArray<NSString *> *c in controls) [ends addObject:[self control:c name:field(r, 2)]];
    NSStackView *right = [NSStackView stackViewWithViews:ends];
    right.spacing = 10;
    right.translatesAutoresizingMaskIntoConstraints = NO;
    [right setHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    [row addSubview:left];
    [row addSubview:right];
    [NSLayoutConstraint activateConstraints:@[
        [row.heightAnchor constraintGreaterThanOrEqualToConstant:42],
        [left.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:kInset],
        [left.trailingAnchor constraintLessThanOrEqualToAnchor:right.leadingAnchor constant:-16],
        [left.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
        [left.topAnchor constraintGreaterThanOrEqualToAnchor:row.topAnchor constant:9],
        [left.bottomAnchor constraintLessThanOrEqualToAnchor:row.bottomAnchor constant:-9],
        [right.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-kInset],
        [right.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
    ]];
    return row;
}

- (NSView *)about:(NSArray<NSString *> *)h {
    // Not applicationIconImage, which can hold up the window for minutes when macOS is slow to make it.
    NSImageView *icon = [NSImageView new];
    __weak NSImageView *later = icon;
    bloodcast_file_icon(NSBundle.mainBundle.bundlePath, 80, self.window.backingScaleFactor ?: 2.0, ^(NSImage *i) { later.image = i; });
    [icon.widthAnchor constraintEqualToConstant:80].active = YES;
    [icon.heightAnchor constraintEqualToConstant:80].active = YES;
    icon.accessibilityElement = NO;
    NSStackView *s = [NSStackView stackViewWithViews:@[icon, label(field(h, 1), 22, NSFontWeightBold, NSColor.labelColor), label(field(h, 2), 13, NSFontWeightRegular, NSColor.secondaryLabelColor), label(field(h, 3), 11, NSFontWeightRegular, NSColor.tertiaryLabelColor)]];
    s.orientation = NSUserInterfaceLayoutOrientationVertical;
    s.alignment = NSLayoutAttributeCenterX;
    s.spacing = 3;
    return s;
}

// The page anew, when other rows are on it than before.
- (void)lay_out:(NSArray<NSArray<NSString *> *> *)lines {
    [self.controls removeAllObjects];
    [self.subs removeAllObjects];
    BloodcastPage *page = [BloodcastPage new];
    page.translatesAutoresizingMaskIntoConstraints = NO;
    NSStackView *all = [NSStackView new];
    all.orientation = NSUserInterfaceLayoutOrientationVertical;
    all.alignment = NSLayoutAttributeLeading;
    all.spacing = 20;
    all.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:all];
    NSStackView *card = nil;
    for (NSUInteger i = 0; i < lines.count; i++) {
        NSArray<NSString *> *l = lines[i];
        NSString *kind = field(l, 0);
        NSView *add = nil;
        if ([kind isEqualToString:@"H"]) {
            add = [self about:l];
        } else if ([kind isEqualToString:@"E"]) {
            add = paragraph(field(l, 1), 13, NSColor.secondaryLabelColor);
        } else if ([kind isEqualToString:@"G"]) {
            BloodcastCard *ground = [BloodcastCard new];
            ground.wantsLayer = YES;
            card = [NSStackView new];
            card.orientation = NSUserInterfaceLayoutOrientationVertical;
            card.spacing = 0;
            card.translatesAutoresizingMaskIntoConstraints = NO;
            [ground addSubview:card];
            [NSLayoutConstraint activateConstraints:@[[card.topAnchor constraintEqualToAnchor:ground.topAnchor], [card.bottomAnchor constraintEqualToAnchor:ground.bottomAnchor], [card.leadingAnchor constraintEqualToAnchor:ground.leadingAnchor], [card.trailingAnchor constraintEqualToAnchor:ground.trailingAnchor]]];
            if (field(l, 1).length) {
                NSTextField *t = label(field(l, 1), 13, NSFontWeightSemibold, NSColor.labelColor);
                NSView *box = [NSView new];
                [box addSubview:t];
                [NSLayoutConstraint activateConstraints:@[[t.leadingAnchor constraintEqualToAnchor:box.leadingAnchor constant:kInset], [t.topAnchor constraintEqualToAnchor:box.topAnchor], [t.bottomAnchor constraintEqualToAnchor:box.bottomAnchor]]];
                [all addArrangedSubview:box];
                [box.widthAnchor constraintEqualToAnchor:all.widthAnchor].active = YES;
                [all setCustomSpacing:8 afterView:box];
            }
            add = ground;
        } else if ([kind isEqualToString:@"F"]) {
            NSTextField *t = paragraph(field(l, 1), 11, NSColor.secondaryLabelColor);
            NSView *box = [NSView new];
            [box addSubview:t];
            [NSLayoutConstraint activateConstraints:@[[t.leadingAnchor constraintEqualToAnchor:box.leadingAnchor constant:kInset], [t.trailingAnchor constraintEqualToAnchor:box.trailingAnchor constant:-kInset], [t.topAnchor constraintEqualToAnchor:box.topAnchor], [t.bottomAnchor constraintEqualToAnchor:box.bottomAnchor]]];
            [all setCustomSpacing:8 afterView:all.arrangedSubviews.lastObject];
            add = box;
        } else if ([kind isEqualToString:@"R"]) {
            NSMutableArray *controls = [NSMutableArray array];
            while (i + 1 < lines.count && [field(lines[i + 1], 0) isEqualToString:@"C"]) [controls addObject:lines[++i]];
            if (card.arrangedSubviews.count) {
                NSBox *line = [NSBox new];
                line.boxType = NSBoxSeparator;
                [card addArrangedSubview:line];
                [line.widthAnchor constraintEqualToAnchor:card.widthAnchor constant:-2 * kInset].active = YES;
            }
            NSView *row = [self row:l controls:controls];
            [card addArrangedSubview:row];
            [row.widthAnchor constraintEqualToAnchor:card.widthAnchor].active = YES;
        }
        if (add) {
            [all addArrangedSubview:add];
            [add.widthAnchor constraintEqualToAnchor:all.widthAnchor].active = YES;
        }
    }
    self.scroll.documentView = page;
    NSClipView *clip = self.scroll.contentView;
    NSLayoutConstraint *wide = [all.widthAnchor constraintEqualToAnchor:page.widthAnchor constant:-2 * kMargin];
    wide.priority = NSLayoutPriorityDefaultHigh;
    [NSLayoutConstraint activateConstraints:@[
        [page.leadingAnchor constraintEqualToAnchor:clip.leadingAnchor], [page.widthAnchor constraintEqualToAnchor:clip.widthAnchor], [page.topAnchor constraintEqualToAnchor:clip.topAnchor],
        [all.topAnchor constraintEqualToAnchor:page.topAnchor constant:8], [all.bottomAnchor constraintEqualToAnchor:page.bottomAnchor constant:-kMargin],
        [all.centerXAnchor constraintEqualToAnchor:page.centerXAnchor], [all.widthAnchor constraintLessThanOrEqualToConstant:kWidest], wide,
    ]];
}

- (void)say:(NSString *)text bad:(BOOL)bad {
    if ([text isEqualToString:self.shown_note]) return;
    self.shown_note = text;
    self.note_box.hidden = !text.length;
    self.note.stringValue = text;
    self.note.textColor = bad ? NSColor.systemRedColor : NSColor.labelColor;
    if (!text.length) return;
    announce(self.window, text);
    if (bad) return;
    // Long enough to read. The same words said again start over.
    NSUInteger mine = ++self.notes;
    int64_t wait = MAX(3000, (int64_t)text.length * 70);
    __weak BloodcastSettings *me = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, wait * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ if (me.notes == mine && [me.shown_note isEqualToString:text]) me.note_box.hidden = YES; });
}

- (void)show:(NSString *)text {
    if ([text isEqualToString:self.last]) return;
    self.last = text;
    NSMutableArray<NSArray<NSString *> *> *pages = [NSMutableArray array], *rows = [NSMutableArray array], *names = [NSMutableArray array], *body = [NSMutableArray array];
    NSArray<NSString *> *w = @[];
    NSMutableString *shape = [NSMutableString string];
    for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
        if (!line.length) continue;
        NSArray<NSString *> *l = [line componentsSeparatedByString:@"\t"];
        unichar kind = [line characterAtIndex:0];
        if (kind == 'W') w = l;
        else if (kind == 'S') [pages addObject:l];
        else if (kind == 'B') [rows addObject:l];
        else if (kind == 'N') [names addObject:l];
        else {
            [body addObject:l];
            // A row that only says or shows something else keeps its controls, so that a switch can slide.
            if (kind == 'R') [shape appendFormat:@"R%@\t%d\n", field(l, 1), field(l, 3).length > 0];
            else if (kind == 'C') {
                [shape appendFormat:@"C%@\t%@", field(l, 1), field(l, 2)];
                if ([field(l, 1) isEqualToString:@"choose"]) for (NSUInteger i = 4; i < l.count; i += 2) [shape appendString:l[i]];
                [shape appendString:@"\n"];
            } else [shape appendFormat:@"%@\n", line];
        }
    }
    self.filling = YES;
    self.recording = field(w, 7);
    if (![pages isEqualToArray:self.pages]) { self.pages = pages; [self.side reloadData]; }
    BOOL searching = [field(w, 4) stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet].length > 0;
    NSInteger page = searching ? -1 : field(w, 1).integerValue;
    if (page < 0) [self.side deselectAll:nil];
    else if (self.side.selectedRow != page) [self.side selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)page] byExtendingSelection:NO];
    if (![self.find.stringValue isEqualToString:field(w, 4)]) self.find.stringValue = field(w, 4);
    self.window.title = field(w, 8);
    NSArray<NSToolbarItem *> *ways = self.ways.subitems;
    if (ways.count == 2) { ways[0].enabled = [field(w, 5) isEqualToString:@"1"]; ways[1].enabled = [field(w, 6) isEqualToString:@"1"]; }

    BOOL table = [field(w, 9) isEqualToString:@"1"];
    self.scroll.hidden = table;
    self.grid.hidden = self.head.hidden = !table;
    self.none.hidden = !table || rows.count;
    if (table) {
        if ((NSUInteger)self.shown.numberOfItems != names.count) { [self.shown removeAllItems]; for (NSArray<NSString *> *n in names) [self.shown addItemWithTitle:field(n, 1)]; }
        [self.shown selectItemAtIndex:field(w, 11).integerValue];
        if (![self.find_target.stringValue isEqualToString:field(w, 10)]) self.find_target.stringValue = field(w, 10);
        [self fill_table:rows];
        self.none.stringValue = field(body.firstObject, 1);
        self.shape = nil;
    } else {
        NSString *where = searching ? @"find" : field(w, 1);
        BOOL moved = ![where isEqualToString:self.where];
        NSString *held = nil;
        if (![shape isEqualToString:self.shape]) {
            NSClipView *clip = self.scroll.contentView;
            NSPoint at = clip.bounds.origin;
            NSResponder *had = self.window.firstResponder;
            for (NSString *key in self.controls) if (self.controls[key] == had) held = key;
            [self lay_out:body];
            self.shape = shape;
            self.fresh = YES;
            [self.scroll layoutSubtreeIfNeeded];
            [clip scrollToPoint:moved ? NSMakePoint(0, -clip.contentInsets.top) : at];
            [self.scroll reflectScrolledClipView:clip];
        }
        NSString *name = @"", *help = @"";
        for (NSArray<NSString *> *l in body) {
            if ([field(l, 0) isEqualToString:@"R"]) {
                name = field(l, 2);
                help = field(l, 3);
                NSTextField *sub = self.subs[field(l, 1)];
                sub.stringValue = field(l, 3).length ? field(l, 3) : name;
                sub.textColor = [field(l, 4) isEqualToString:@"1"] ? NSColor.systemRedColor : field(l, 3).length ? NSColor.secondaryLabelColor : NSColor.labelColor;
            } else if ([field(l, 0) isEqualToString:@"C"]) [self fill_control:l name:name help:help];
        }
        self.fresh = NO;
        // The keyboard stays on the control that brought other rows, such as the switch of the history.
        if (held && !moved && self.controls[held]) [self.window makeFirstResponder:self.controls[held]];
        self.where = where;
    }
    [self say:field(w, 2) bad:[field(w, 3) isEqualToString:@"1"]];
    self.filling = NO;
}

// Shows the window in front of every other app's and gives it the keyboard and the menu bar. The palette went
// just before, which hands the front to another app, and Bloodcast is turning from an app without a menu bar into
// one with it. Either can finish late and put the window behind others, so this goes on until all is as it should
// be, for a second at most, or until the palette opens again: that one goes in front, and hides when it is pushed away.
- (void)come_forward:(int)tries {
    NSWindow *w = self.window;
    if (NSApp.hidden) [NSApp unhideWithoutActivation];
    if (w.miniaturized) [w deminiaturize:nil];
    [w makeKeyAndOrderFront:nil];
    [w orderFrontRegardless];
    if (!NSApp.active) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
        [NSRunningApplication.currentApplication activateWithOptions:NSApplicationActivateAllWindows];
    }
    if (tries <= 0) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        bool there = NSApp.active && w.keyWindow && w.visible && !NSApp.hidden && NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == getpid();
        if (g_settings == self && !w.miniaturized && !there && !bloodcast_palette_window().visible) [self come_forward:tries - 1];
    });
}
@end

NSWindow *bloodcast_settings_window(void) { return g_settings.window; }

// macOS goes to the desktop that an app's windows are on when the app comes forward. So when Settings is on another
// one than the palette is about to open on, such as behind a full-screen app, it steps aside until the palette is gone.
static __weak NSWindow *g_aside;

void bloodcast_settings_aside(void) {
    NSWindow *w = g_settings.window;
    if (!w.visible || w.onActiveSpace) return;
    g_aside = w;
    [w orderOut:nil];
}

// Once the app from before is in front again, or macOS would still go to that desktop.
void bloodcast_settings_back(void) {
    if (!g_aside) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 400 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        NSWindow *w = g_aside;
        // The palette may be open again, and hides again later.
        if (!w || bloodcast_palette_window().visible) return;
        g_aside = nil;
        if (w == g_settings.window && !w.visible) [w orderBack:nil];
    });
}

// Opens the window with `text` in it, on the display the pointer is on, or brings it to the front.
void bloodcast_form_open(const uint8_t *text, size_t len) {
    @autoreleasepool {
        BOOL fresh = !g_settings;
        if (fresh) {
            [g_events removeAllObjects];
            g_settings = [BloodcastSettings new];
            [g_settings build];
        }
        [g_settings show:bloodcast_text_of(text, len)];
        NSWindow *w = g_settings.window;
        if (fresh) {
            NSRect room = bloodcast_pointed_screen().visibleFrame, f = w.frame;
            f.size.height = MIN(f.size.height, room.size.height);
            [w setFrame:NSMakeRect(round(NSMidX(room) - f.size.width / 2), round(NSMidY(room) - f.size.height / 2), f.size.width, f.size.height) display:NO];
        }
        [g_settings come_forward:20];
    }
}

// Shows `text`, if the window is open.
void bloodcast_form_show(const uint8_t *text, size_t len) {
    @autoreleasepool { [g_settings show:bloodcast_text_of(text, len)]; }
}

// Closes the window. An alias that was still being typed is left behind as an event.
void bloodcast_form_close(void) {
    @autoreleasepool {
        BloodcastSettings *s = g_settings;
        s.window.delegate = nil;
        [s.window makeFirstResponder:nil];
        g_settings = nil;
        s.find.delegate = s.find_target.delegate = nil;
        [s.window close];
    }
}

// Writes what the user did first and was not told of yet, as key, tab and value. Returns its length, or 0.
uint64_t bloodcast_form_event(uint8_t *out, size_t cap) {
    NSString *e = g_events.firstObject;
    if (!e) return 0;
    [g_events removeObjectAtIndex:0];
    return bloodcast_put_text(e, out, cap);
}

// Lets the user choose an app, and tells its name as the event `skipped`.
void bloodcast_form_choose_app(void) {
    if (!g_settings) return;
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.allowedContentTypes = @[UTTypeApplicationBundle];
    p.directoryURL = [NSURL fileURLWithPath:@"/Applications"];
    p.prompt = @"Add";
    p.message = @"Choose an app whose copies Bloodcast should never keep.";
    [p beginSheetModalForWindow:g_settings.window completionHandler:^(NSModalResponse r) {
        NSString *path = r == NSModalResponseOK ? p.URL.path : nil;
        NSString *name = path ? [NSFileManager.defaultManager displayNameAtPath:path] : @"";
        // Finder can be set to show the ending.
        if (path) tell(@"skipped", [name.pathExtension isEqualToString:@"app"] ? name.stringByDeletingPathExtension : name);
    }];
}

void bloodcast_form_choose_export(void) {
    if (!g_settings) return;
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.allowedContentTypes = @[UTTypeJSON];
    p.prompt = @"Preview";
    p.message = @"Choose the .json file from Raycast’s Export Snippets or Export Quicklinks.";
    [p beginSheetModalForWindow:g_settings.window completionHandler:^(NSModalResponse r) {
        if (r == NSModalResponseOK && p.URL.path) tell(@"import_file", p.URL.path);
    }];
}

// The settings window above is AppKit's own, so these do nothing here: the drawn one of Linux asks them.
void bloodcast_form_record(uint64_t on) {}
uint64_t bloodcast_desktop_colors(void) { return 0; }
void bloodcast_drag_window(void) {}

// For the self-check. Clicks the control that `form` named, as "switch:switch:files" or "push:clear", or a row
// of the sidebar as "side:2". Returns 0 when there is none.
uint64_t bloodcast_form_press(const uint8_t *name, size_t len) {
    NSString *n = bloodcast_text_of(name, len);
    if ([n hasPrefix:@"side:"]) { [g_settings.side selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)[n substringFromIndex:5].integerValue] byExtendingSelection:NO]; return g_settings != nil; }
    NSView *v = g_settings.controls[n];
    if ([n hasPrefix:@"row:"]) {
        for (NSUInteger i = 0; i < g_settings.rows.count; i++) {
            if (![field(g_settings.rows[i], 1) isEqualToString:[n substringFromIndex:4]]) continue;
            v = [g_settings.table viewAtColumn:2 row:(NSInteger)i makeIfNecessary:YES].subviews.firstObject;
        }
    }
    if (![v isKindOfClass:NSControl.class]) return 0;
    [(NSControl *)v performClick:nil];
    return 1;
}

// For the self-check. Sends a real key to the window: `ch` with `mods` as in `bloodcast_shortcut_taken`.
void bloodcast_form_key(uint64_t ch, uint64_t code, uint64_t mods) {
    NSWindow *w = g_settings.window;
    unichar c = (unichar)ch;
    NSString *s = [NSString stringWithCharacters:&c length:1];
    NSEventModifierFlags f = (mods & 1 ? NSEventModifierFlagCommand : 0) | (mods & 2 ? NSEventModifierFlagShift : 0) | (mods & 4 ? NSEventModifierFlagOption : 0) | (mods & 8 ? NSEventModifierFlagControl : 0);
    NSEvent *e = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:f timestamp:NSProcessInfo.processInfo.systemUptime
                              windowNumber:w.windowNumber context:nil characters:s charactersIgnoringModifiers:s isARepeat:NO keyCode:(unsigned short)code];
    [NSApp postEvent:e atStart:NO];
}

// For the self-check: 1 the window is on screen, 2 it has the keyboard, 4 Bloodcast is the app in front, 8 no
// ordinary window of another app is above it, 16 all three of its buttons work.
uint64_t bloodcast_form_state(void) {
    NSWindow *w = g_settings.window;
    if (!w) return 0;
    uint64_t state = (w.visible ? 1 : 0) | (w.keyWindow ? 2 : 0) | (NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == getpid() ? 4 : 0);
    NSArray *all = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
    for (NSDictionary *o in all) {
        if ([o[(__bridge NSString *)kCGWindowLayer] intValue] != 0) continue;
        if ([o[(__bridge NSString *)kCGWindowNumber] integerValue] == w.windowNumber) state |= 8;
        break;
    }
    if ([w standardWindowButton:NSWindowCloseButton].enabled && [w standardWindowButton:NSWindowMiniaturizeButton].enabled && [w standardWindowButton:NSWindowZoomButton].enabled) state |= 16;
    return state;
}
