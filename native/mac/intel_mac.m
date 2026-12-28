// Whole letters on Intel Macs.
//
// Metal can get Blood's letter shader wrong on Intel, and leave holes in the letters. It gets it right without the
// line that skips empty pixels, which draw nothing anyway. So on Intel the shaders are compiled from Blood's own
// source, which is in the app too, without that line.
#include "shared.h"

#ifdef __x86_64__
#import <Metal/Metal.h>
#import <objc/runtime.h>

static id<MTLLibrary> (*g_compile)(id, SEL, NSString *, MTLCompileOptions *, NSError **);
static id<MTLLibrary> (*g_load)(id, SEL, dispatch_data_t, NSError **);

static id<MTLLibrary> compile(id device, SEL name, NSString *source, MTLCompileOptions *options, NSError **error) {
    NSRange from = [source rangeOfString:@"fragment float4 glyph_fs("];
    if (from.location != NSNotFound) {
        NSRange line = [source rangeOfString:@"if (cov <= 0.002f) discard_fragment();" options:0 range:NSMakeRange(from.location, source.length - from.location)];
        if (line.location != NSNotFound) source = [source stringByReplacingCharactersInRange:line withString:@""];
    }
    return g_compile(device, name, source, options, error);
}

// Without its compiled shaders Blood takes the source. What macOS loads for itself stays.
static id<MTLLibrary> load(id device, SEL name, dispatch_data_t data, NSError **error) {
    id<MTLLibrary> library = g_load(device, name, data, error);
    return [library.functionNames containsObject:@"glyph_fs"] ? nil : library;
}

static IMP put(Class c, SEL name, IMP ours) {
    Method m = class_getInstanceMethod(c, name);
    IMP before = method_getImplementation(m);
    class_replaceMethod(c, name, ours, method_getTypeEncoding(m));
    return before;
}

void bloodcast_whole_letters(void) {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device || g_compile) return;
    Class c = object_getClass(device);
    g_compile = (id<MTLLibrary> (*)(id, SEL, NSString *, MTLCompileOptions *, NSError **))put(c, @selector(newLibraryWithSource:options:error:), (IMP)compile);
    g_load = (id<MTLLibrary> (*)(id, SEL, dispatch_data_t, NSError **))put(c, @selector(newLibraryWithData:error:), (IMP)load);
}
#else
void bloodcast_whole_letters(void) {}
#endif
