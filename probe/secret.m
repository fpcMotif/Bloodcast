#import <AppKit/AppKit.h>
int main(void) {
    NSPasteboard *pb = NSPasteboard.generalPasteboard;
    [pb clearContents];
    [pb setString:@"kept secret" forType:NSPasteboardTypeString];
    [pb setData:NSData.data forType:@"org.nspasteboard.ConcealedType"];
}
