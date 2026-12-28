// Drives the real app: key CODE FLAGS, type TEXT, app NAME (what it has), see WHAT, front NAME
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
static id ax(id e, CFStringRef k) { CFTypeRef x = NULL; if (e) AXUIElementCopyAttributeValue((__bridge AXUIElementRef)e, k, &x); return CFBridgingRelease(x); }
int main(int c, char **v) { @autoreleasepool { NSString *w = @(v[1]);
    if ([w isEqual:@"key"]) for (int d = 1; d >= 0; d--) { CGEventRef e = CGEventCreateKeyboardEvent(NULL, atoi(v[2]), d); CGEventSetFlags(e, strtoull(v[3], 0, 0)); CGEventPost(kCGHIDEventTap, e); usleep(40000); }
    if ([w isEqual:@"type"]) for (char *p = v[2]; *p; p++) { UniChar u = *p; for (int d = 1; d >= 0; d--) { CGEventRef e = CGEventCreateKeyboardEvent(NULL, 0, d); CGEventKeyboardSetUnicodeString(e, 1, &u); CGEventSetFlags(e, 0); CGEventPost(kCGHIDEventTap, e); usleep(12000); } }
    if ([w isEqual:@"front"]) { for (NSRunningApplication *r in NSWorkspace.sharedWorkspace.runningApplications) if ([r.localizedName isEqual:@(v[2])]) [r activateWithOptions:0]; }
    if ([w isEqual:@"see"]) { bool on = false; for (NSDictionary *i in CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, 0))) { CGRect r; CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)i[(id)kCGWindowBounds], &r); if ([i[(id)kCGWindowOwnerName] caseInsensitiveCompare:@"bloodcast"] == 0 && r.size.width > 300) on = true; }
        printf("%-52s palette %s, front %s\n", v[2], on ? "ON " : "off", NSWorkspace.sharedWorkspace.frontmostApplication.localizedName.UTF8String); }
    if ([w isEqual:@"app"]) for (NSRunningApplication *r in NSWorkspace.sharedWorkspace.runningApplications) if ([r.localizedName isEqual:@(v[2])]) { id a = CFBridgingRelease(AXUIElementCreateApplication(r.processIdentifier)); NSMutableArray *n = [NSMutableArray new]; for (id x in ax(a, kAXWindowsAttribute)) [n addObject:ax(x, kAXTitleAttribute) ?: @"?"]; id f = ax(a, kAXFocusedUIElementAttribute); printf("   %s: windows [%s], selected '%s', text '%s'\n", v[2], [n componentsJoinedByString:@" | "].UTF8String, [[ax(f, kAXSelectedTextAttribute) description] UTF8String] ?: "-", [[ax(f, kAXValueAttribute) description] UTF8String] ?: "-"); }
} return 0; }
