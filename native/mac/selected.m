// The text that is selected in the app the palette was opened over, read through Accessibility.
#import "shared.h"
#import <ApplicationServices/ApplicationServices.h>
#include <unistd.h>

int64_t bloodcast_target(void);
uint64_t bloodcast_can_paste(void);

static id fact(AXUIElementRef of, CFStringRef name) {
    CFTypeRef value = NULL;
    return AXUIElementCopyAttributeValue(of, name, &value) == kAXErrorSuccess ? CFBridgingRelease(value) : nil;
}

// What is selected where the cursor is, `""` when nothing is, or nil when the app doesn't say.
static NSString *selected_in(AXUIElementRef app) {
    id focus = fact(app, kAXFocusedUIElementAttribute);
    if (!focus) return nil;
    AXUIElementRef element = (__bridge AXUIElementRef)focus;
    if ([fact(element, kAXSubroleAttribute) isEqual:(__bridge id)kAXSecureTextFieldSubrole]) return @"";
    id text = fact(element, kAXSelectedTextAttribute);
    if ([text isKindOfClass:NSString.class] && [text length]) return text;
    // Web pages know their selection as a range of marks.
    id range = fact(element, CFSTR("AXSelectedTextMarkerRange"));
    CFTypeRef value = NULL;
    if (range && AXUIElementCopyParameterizedAttributeValue(element, CFSTR("AXStringForTextMarkerRange"), (__bridge CFTypeRef)range, &value) == kAXErrorSuccess) text = CFBridgingRelease(value);
    return [text isKindOfClass:NSString.class] ? text : nil;
}

// Copies the selected text. Returns its byte count, 0 when there is none, -1 when macOS wants the user's permission
// first, or -2 when it is longer than `cap`.
int64_t bloodcast_selected_text(uint8_t *out, size_t cap) {
    @autoreleasepool {
        if (bloodcast_target() <= 0) return 0;
        if (!bloodcast_can_paste()) return -1;
        AXUIElementRef app = AXUIElementCreateApplication((pid_t)bloodcast_target());
        AXUIElementSetMessagingTimeout(app, 0.5);
        NSString *text = selected_in(app);
        if (!text) {
            // Apps built on Chromium describe their pages only once somebody asks for it, and need a moment.
            CFStringRef ask[] = { CFSTR("AXManualAccessibility"), CFSTR("AXEnhancedUserInterface") };
            for (int i = 0; i < 2; i++) AXUIElementSetAttributeValue(app, ask[i], kCFBooleanTrue);
            for (int i = 0; i < 10 && !text.length; i++) {
                usleep(50000);
                text = selected_in(app);
            }
            // Left on, the second one makes windows move slowly.
            AXUIElementSetAttributeValue(app, ask[1], kCFBooleanFalse);
        }
        CFRelease(app);
        NSUInteger len = [text lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        if (len > cap) return -2;
        if (len) memcpy(out, text.UTF8String, len);
        return (int64_t)len;
    }
}
