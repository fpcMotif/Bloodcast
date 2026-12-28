// An app that draws its text itself, tells Accessibility nothing about it, and copies it after WAIT ms.
#import <AppKit/AppKit.h>
@interface V : NSView
@end
@implementation V
- (BOOL)acceptsFirstResponder { return YES; }
- (void)keyDown:(NSEvent *)e { (void)e; }
- (BOOL)performKeyEquivalent:(NSEvent *)e {
    if (!(e.modifierFlags & NSEventModifierFlagCommand) || ![e.charactersIgnoringModifiers isEqual:@"c"]) return NO;
    int wait = atoi(getenv("WAIT") ?: "0");
    fprintf(stderr, "asked to copy\n");
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, wait * (int64_t)NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        [pb clearContents];
        [pb setString:@"slow words" forType:NSPasteboardTypeString];
        fprintf(stderr, "copied\n");
    });
    return YES;
}
- (void)drawRect:(NSRect)r { [NSColor.whiteColor set]; NSRectFill(r); [@"slow words" drawAtPoint:NSMakePoint(20, 20) withAttributes:nil]; }
@end
int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(80, 80, 400, 200) styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
        V *v = [V new];
        w.contentView = v;
        w.title = @"Slow";
        [w makeKeyAndOrderFront:nil];
        [w makeFirstResponder:v];
        [NSApp activateIgnoringOtherApps:YES];
        [NSApp run];
    }
}
