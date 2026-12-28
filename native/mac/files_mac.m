// Files, screenshots and pictures: asking Spotlight, thumbnails, Quick Look, what a file is, the text in
// screenshots, and copied pictures. Everything happens on this Mac, off the main thread where it can take a
// while, and `bloodcast_wake_loop` tells the loop to come for the outcome.
#import "shared.h"
#import <CoreServices/CoreServices.h>
#import <QuickLookThumbnailing/QuickLookThumbnailing.h>
#import <QuickLookUI/QuickLookUI.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <Vision/Vision.h>
#include <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/stat.h>

// Spotlight stops at this many matches on the whole Mac, and only then leaves out those outside the place that
// is searched. So it is far above what is needed, and the newest come first.
static const CFIndex kGather = 50000;
static const NSUInteger kListed = 90;

// Text in screenshots, by path, with the time the file was last changed in front.
static NSMutableDictionary<NSString *, NSString *> *g_texts;
static NSTask *g_reader;
static NSUInteger g_unread;
// When the reader was started, until it gives its first answer.
static CFAbsoluteTime g_first_since;

#pragma mark Looking for files

static dispatch_queue_t search_queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = dispatch_queue_create("bloodcast.search", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0)); });
    return q;
}

static NSString *quoted(NSString *word) {
    NSMutableString *s = [word mutableCopy];
    for (NSString *c in @[@"\\", @"\"", @"*", @"'"]) [s replaceOccurrencesOfString:c withString:[@"\\" stringByAppendingString:c] options:0 range:NSMakeRange(0, s.length)];
    return s;
}

static NSArray<NSString *> *words_in(NSString *query) {
    return [[query componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceCharacterSet] filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"length > 0"]];
}

// One letter for what a file is: d folder, i image, v video, a audio, t document, z archive, o anything else.
static char kind_of(NSArray<NSString *> *tree) {
    if ([tree containsObject:@"com.apple.application"]) return 'p';
    if ([tree containsObject:@"public.folder"]) return 'd';
    if ([tree containsObject:@"public.image"]) return 'i';
    if ([tree containsObject:@"public.movie"]) return 'v';
    if ([tree containsObject:@"public.audio"]) return 'a';
    if ([tree containsObject:@"public.archive"] || [tree containsObject:@"public.disk-image"]) return 'z';
    if ([tree containsObject:@"public.composite-content"] || [tree containsObject:@"public.text"] || [tree containsObject:@"public.presentation"] || [tree containsObject:@"public.spreadsheet"]) return 't';
    return 'o';
}

static NSString *condition_for(char kind) {
    switch (kind) {
        case 'd': return @"kMDItemContentTypeTree == \"public.folder\"";
        case 'i': return @"kMDItemContentTypeTree == \"public.image\"";
        case 'v': return @"kMDItemContentTypeTree == \"public.movie\"";
        case 'a': return @"kMDItemContentTypeTree == \"public.audio\"";
        case 'z': return @"(kMDItemContentTypeTree == \"public.archive\" || kMDItemContentTypeTree == \"public.disk-image\")";
        case 't': return @"(kMDItemContentTypeTree == \"public.composite-content\" || kMDItemContentTypeTree == \"public.text\" || kMDItemContentTypeTree == \"public.presentation\" || kMDItemContentTypeTree == \"public.spreadsheet\")";
        default: return nil;
    }
}

static NSArray<NSString *> *scope_for(NSString *place) {
    NSString *home = NSHomeDirectory();
    if ([place isEqualToString:@"mac"]) return nil;
    if ([place isEqualToString:@"documents"]) return @[[home stringByAppendingPathComponent:@"Desktop"], [home stringByAppendingPathComponent:@"Documents"], [home stringByAppendingPathComponent:@"Downloads"]];
    return @[home];
}

// Parts of apps, caches and what tools keep for themselves are nobody's files.
static bool is_clutter(NSString *path) {
    if ([path containsString:@"/node_modules/"] || [path containsString:@"/."] || [path containsString:@".app/"]) return true;
    NSRange library = [path rangeOfString:@"/Library/"];
    // Files in iCloud Drive live there too.
    return library.location != NSNotFound && ![path containsString:@"/Library/Mobile Documents/"] && ![path containsString:@"/Library/CloudStorage/"];
}

// How well a name fits: whole, from its start, from the start of a word, or anywhere.
static double fit_of(NSString *name, NSArray<NSString *> *words) {
    if (!words.count) return 0;
    double sum = 0;
    NSString *bare = name.stringByDeletingPathExtension;
    NSStringCompareOptions how = NSCaseInsensitiveSearch | NSDiacriticInsensitiveSearch;
    for (NSString *w in words) {
        NSRange r = [name rangeOfString:w options:how];
        if (r.location == NSNotFound) return -1;
        bool start = r.location == 0 || ![NSCharacterSet.alphanumericCharacterSet characterIsMember:[name characterAtIndex:r.location - 1]];
        sum += r.location == 0 ? 3 : start ? 2 : 1;
    }
    NSString *all = [words componentsJoinedByString:@" "];
    if ([bare compare:all options:how] == NSOrderedSame || [name compare:all options:how] == NSOrderedSame) return 6;
    return sum / words.count + 0.5 * MIN(1.0, (double)all.length / MAX(1, bare.length));
}

// Has the newest matches come first, by the date `by`, also when there are more than Spotlight may give.
CF_RETURNS_RETAINED static MDQueryRef newest_first(NSString *condition, NSArray *values, CFStringRef by) {
    MDQueryRef q = MDQueryCreate(NULL, (__bridge CFStringRef)condition, (__bridge CFArrayRef)values, (__bridge CFArrayRef)@[(__bridge id)by]);
    if (!q) return NULL;
    MDQuerySetSortOptionFlagsForAttribute(q, by, kMDQueryReverseSortOrderFlag);
    MDQuerySetMaxCount(q, kGather);
    return q;
}

static NSString *line_for(NSString *path, char kind, NSDate *when, long long size) {
    static NSDateFormatter *time, *day;
    if (!time) {
        time = [NSDateFormatter new];
        time.dateStyle = NSDateFormatterNoStyle;
        time.timeStyle = NSDateFormatterShortStyle;
        day = [NSDateFormatter new];
        day.dateStyle = NSDateFormatterFullStyle;
        day.timeStyle = NSDateFormatterNoStyle;
        day.doesRelativeDateFormatting = YES;
    }
    return [NSString stringWithFormat:@"%@\t%c\t%lld\t%lld\t%@\t%@", path, kind, (long long)when.timeIntervalSince1970, size, [time stringFromDate:when], [day stringFromDate:when]];
}

static NSArray<NSString *> *find_files(NSString *query, char kind, NSString *place, NSUInteger most) {
    NSArray<NSString *> *words = words_in(query);
    NSMutableArray<NSString *> *all = [NSMutableArray array];
    for (NSString *w in words) {
        // A letter or two is in nearly every name, so those have to start a word.
        [all addObject:w.length < 3 ? [NSString stringWithFormat:@"kMDItemFSName == \"%@*\"cdw", quoted(w)] : [NSString stringWithFormat:@"kMDItemFSName == \"*%@*\"cd", quoted(w)]];
    }
    NSString *only = condition_for(kind);
    if (only) [all addObject:only];
    if (!words.count) [all addObject:only ? @"kMDItemFSContentChangeDate >= $time.today(-60)" : @"kMDItemLastUsedDate >= $time.today(-60)"];
    if (kind != 'd' && !words.count) [all addObject:@"kMDItemContentTypeTree != \"public.folder\""];
    [all addObject:@"kMDItemContentTypeTree != \"com.apple.application\""];
    NSArray *values = @[(__bridge id)kMDItemFSName, (__bridge id)kMDItemFSContentChangeDate, (__bridge id)kMDItemLastUsedDate, (__bridge id)kMDItemFSSize, (__bridge id)kMDItemContentTypeTree];
    MDQueryRef q = newest_first([all componentsJoinedByString:@" && "], values, words.count || only ? kMDItemFSContentChangeDate : kMDItemLastUsedDate);
    if (!q) return @[];
    NSArray *scope = scope_for(place);
    if (scope) MDQuerySetSearchScope(q, (__bridge CFArrayRef)scope, 0);
    else MDQuerySetSearchScope(q, (__bridge CFArrayRef)@[(__bridge id)kMDQueryScopeComputer], 0);
    NSMutableArray<NSString *> *out = [NSMutableArray array];
    if (MDQueryExecute(q, kMDQuerySynchronous)) {
        CFIndex n = MDQueryGetResultCount(q);
        NSMutableArray<NSArray *> *ranked = [NSMutableArray arrayWithCapacity:(NSUInteger)n];
        NSDate *now = NSDate.date;
        for (CFIndex i = 0; i < n; i++) {
            NSString *name = (__bridge id)MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemFSName, i);
            NSDate *used = (__bridge id)MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemLastUsedDate, i), *changed = (__bridge id)MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemFSContentChangeDate, i);
            NSDate *when = used && [used compare:changed ?: used] != NSOrderedAscending ? used : changed;
            double days = when ? MAX(0, [now timeIntervalSinceDate:when] / 86400) : 3650;
            double fit = fit_of(name ?: @"", words);
            // What was used lately is worth about as much as a better place in the name.
            [ranked addObject:@[@(words.count ? fit + 1.2 / (1 + days / 14) : -days), @(i), when ?: NSDate.distantPast]];
        }
        [ranked sortUsingComparator:^NSComparisonResult(NSArray *a, NSArray *b) { return [b[0] compare:a[0]]; }];
        for (NSArray *r in ranked) {
            CFIndex i = [r[1] longValue];
            MDItemRef item = (MDItemRef)MDQueryGetResultAtIndex(q, i);
            NSString *path = CFBridgingRelease(MDItemCopyAttribute(item, kMDItemPath));
            if (!path || is_clutter(path) || [path containsString:@"\t"] || [path containsString:@"\n"]) continue;
            NSArray *tree = (__bridge id)MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemContentTypeTree, i);
            NSNumber *size = (__bridge id)MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemFSSize, i);
            [out addObject:line_for(path, kind_of(tree), r[2], size.longLongValue)];
            if (out.count >= most) break;
        }
    }
    CFRelease(q);
    return out;
}

static NSString *key_of(NSString *path, NSDate *changed) { return [NSString stringWithFormat:@"%lld:%@", (long long)changed.timeIntervalSince1970, path]; }

static void read_texts(NSArray<NSString *> *keys, uint64_t since);
static void load_texts(uint64_t since);

// Every screenshot, newest first. A word fits its name, the text in it, or the day it was taken, as "friday",
// "yesterday" or "december".
static NSArray<NSString *> *find_screenshots(NSString *query, bool read, uint64_t since) {
    MDQueryRef q = newest_first(@"kMDItemIsScreenCapture == 1", @[(__bridge id)kMDItemFSName, (__bridge id)kMDItemFSCreationDate, (__bridge id)kMDItemFSContentChangeDate, (__bridge id)kMDItemFSSize, (__bridge id)kMDItemContentTypeTree], kMDItemFSCreationDate);
    if (!q) return @[];
    MDQuerySetSearchScope(q, (__bridge CFArrayRef)@[NSHomeDirectory()], 0);
    NSMutableArray<NSString *> *out = [NSMutableArray array], *unread = [NSMutableArray array];
    NSArray<NSString *> *words = words_in(query);
    static NSDateFormatter *day;
    if (!day) { day = [NSDateFormatter new]; day.dateFormat = @"EEEE d MMMM yyyy"; }
    if (MDQueryExecute(q, kMDQuerySynchronous)) {
        NSMutableArray<NSArray *> *all = [NSMutableArray array];
        for (CFIndex i = 0; i < MDQueryGetResultCount(q); i++) {
            NSDate *made = (__bridge id)MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemFSCreationDate, i);
            [all addObject:@[made ?: NSDate.distantPast, @(i)]];
        }
        [all sortUsingComparator:^NSComparisonResult(NSArray *a, NSArray *b) { return [b[0] compare:a[0]]; }];
        for (NSArray *a in all) {
            CFIndex i = [a[1] longValue];
            NSString *path = CFBridgingRelease(MDItemCopyAttribute((MDItemRef)MDQueryGetResultAtIndex(q, i), kMDItemPath));
            if (!path || is_clutter(path) || [path containsString:@"\t"] || [path containsString:@"\n"]) continue;
            NSString *key = key_of(path, (__bridge id)MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemFSContentChangeDate, i));
            NSArray *tree = (__bridge id)MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemContentTypeTree, i);
            char kind = kind_of(tree);
            NSString *text = nil;
            @synchronized (NSApp) { text = g_texts[key]; }
            if (!text && kind == 'i' && unread.count < 400) [unread addObject:key];
            if (words.count) {
                NSString *hay = [@[path.lastPathComponent, text ?: @"", [day stringFromDate:a[0]], [NSCalendar.currentCalendar isDateInToday:a[0]] ? @"today" : [NSCalendar.currentCalendar isDateInYesterday:a[0]] ? @"yesterday" : @""] componentsJoinedByString:@" "];
                bool fits = true;
                for (NSString *w in words) fits = fits && [hay rangeOfString:w options:NSCaseInsensitiveSearch | NSDiacriticInsensitiveSearch].location != NSNotFound;
                if (!fits) continue;
            }
            if (out.count < 300) [out addObject:line_for(path, kind, a[0], [(__bridge id)MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemFSSize, i) longLongValue])];
        }
    }
    CFRelease(q);
    if (read && unread.count) dispatch_async(dispatch_get_main_queue(), ^{ read_texts(unread, since); });
    return out;
}

static _Atomic uint64_t g_asked;
// Counts how often the texts were let go, so that a search or a reading that was under way then keeps nothing.
static _Atomic uint64_t g_forgotten;
static NSString *g_found;

// Looks for files, in the background. `what` is, line by line: "files", "few" or "screenshots", what kind of
// file as a letter or "-", the place, whether to read the text in screenshots, and the query. A newer request
// takes the place of an older one. The outcome comes through `bloodcast_found`.
void bloodcast_look_for(const uint8_t *what, size_t len) {
    NSArray<NSString *> *p = [bloodcast_text_of(what, len) componentsSeparatedByString:@"\n"];
    if (p.count < 5) return;
    uint64_t mine = atomic_fetch_add(&g_asked, 1) + 1, since = g_forgotten;
    dispatch_async(search_queue(), ^{
        if (atomic_load(&g_asked) != mine) return;
        @autoreleasepool {
            if ([p[0] isEqualToString:@"screenshots"]) load_texts(since);
            NSArray<NSString *> *lines = [p[0] isEqualToString:@"screenshots"] ? find_screenshots(p[4], [p[3] isEqualToString:@"1"], since)
                : find_files(p[4], [p[1] isEqualToString:@"-"] ? 0 : (char)[p[1] characterAtIndex:0], p[2], [p[0] isEqualToString:@"few"] ? 5 : kListed);
            NSString *all = [[@[[p componentsJoinedByString:@"\t"]] arrayByAddingObjectsFromArray:lines] componentsJoinedByString:@"\n"];
            dispatch_async(dispatch_get_main_queue(), ^{
                if (atomic_load(&g_asked) != mine) return;
                g_found = all;
                bloodcast_wake_loop();
            });
        }
    });
}

// Writes what was found, once: a line with the request, its parts separated by tabs, then for each file its path,
// kind, time and size. Returns the length, or 0 while there is nothing new. When `out` is too small it only
// returns the length.
uint64_t bloodcast_found(uint8_t *out, size_t cap) {
    if (!g_found) return 0;
    size_t need = [g_found lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    if (need > cap) return need;
    uint64_t n = bloodcast_put_text(g_found, out, cap);
    g_found = nil;
    return n;
}

#pragma mark The text in screenshots

// Reading text takes a lot of memory for a while, so a second Bloodcast does it, and gives everything back when
// it ends. It reads paths and answers each with the path, a tab and the text on one line.
#define READER "--read-text"

uint64_t bloodcast_reader(void) {
    NSArray<NSString *> *arguments = NSProcessInfo.processInfo.arguments;
    if (arguments.count < 2 || ![arguments[1] isEqualToString:@READER]) return 0;
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = getline(&line, &cap, stdin)) > 0) {
        @autoreleasepool {
            NSString *path = [[NSString alloc] initWithBytes:line length:(NSUInteger)(line[n - 1] == '\n' ? n - 1 : n) encoding:NSUTF8StringEncoding];
            if (!path) continue;
            VNRecognizeTextRequest *ask = [VNRecognizeTextRequest new];
            ask.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
            ask.usesLanguageCorrection = NO;
            ask.automaticallyDetectsLanguage = YES;
            NSMutableArray<NSString *> *words = [NSMutableArray array];
            if ([[[VNImageRequestHandler alloc] initWithURL:[NSURL fileURLWithPath:path] options:@{}] performRequests:@[ask] error:nil])
                for (VNRecognizedTextObservation *o in ask.results) if ([o topCandidates:1].firstObject) [words addObject:[o topCandidates:1].firstObject.string];
            NSString *text = [[words componentsJoinedByString:@" "] stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
            // Not in the middle of a character.
            if (text.length > 6000) text = [text substringToIndex:[text rangeOfComposedCharacterSequenceAtIndex:6000].location];
            printf("%s\t%s\n", path.UTF8String, text.UTF8String);
            fflush(stdout);
        }
    }
    free(line);
    return 1;
}

static NSString *cache_path(void) {
    return [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Caches/io.github.chloevpin.bloodcast/screenshots.tsv"];
}

static void save_texts(void);

// The texts are kept between starts in a file that only the user can read. Those of files that changed or went
// are left out.
static void load_texts(uint64_t since) {
    if (g_texts) return;
    NSMutableDictionary *all = [NSMutableDictionary dictionary];
    bool dropped = false;
    for (NSString *line in [[NSString stringWithContentsOfFile:cache_path() encoding:NSUTF8StringEncoding error:nil] componentsSeparatedByString:@"\n"]) {
        NSRange tab = [line rangeOfString:@"\t"], colon = [line rangeOfString:@":"];
        if (tab.location == NSNotFound || colon.location == NSNotFound || colon.location + 1 >= tab.location) continue;
        NSString *key = [line substringToIndex:tab.location];
        struct stat now;
        if (stat([key substringFromIndex:colon.location + 1].fileSystemRepresentation, &now) == 0 && now.st_mtimespec.tv_sec == line.longLongValue) all[key] = [line substringFromIndex:tab.location + 1];
        else dropped = true;
    }
    @synchronized (NSApp) {
        g_texts = g_forgotten == since ? all : [NSMutableDictionary dictionary];
        // What was in a screenshot goes with it.
        if (dropped && g_forgotten == since) save_texts();
    }
}

static void save_texts(void) {
    NSMutableString *all = [NSMutableString string];
    @synchronized (NSApp) { [g_texts enumerateKeysAndObjectsUsingBlock:^(NSString *k, NSString *t, BOOL *stop) { (void)stop; [all appendFormat:@"%@\t%@\n", k, t]; }]; }
    NSString *path = cache_path();
    [NSFileManager.defaultManager createDirectoryAtPath:path.stringByDeletingLastPathComponent withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions: @0700} error:nil];
    int fd = open([path stringByAppendingString:@".new"].fileSystemRepresentation, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return;
    NSData *d = [all dataUsingEncoding:NSUTF8StringEncoding];
    bool whole = write(fd, d.bytes, d.length) == (ssize_t)d.length;
    close(fd);
    if (whole) rename([path stringByAppendingString:@".new"].fileSystemRepresentation, path.fileSystemRepresentation);
    else unlink([path stringByAppendingString:@".new"].fileSystemRepresentation);
}

// Has the texts of the screenshots `keys` read, one after the other, unless they were let go after `since`.
static void read_texts(NSArray<NSString *> *keys, uint64_t since) {
    const char *self = bloodcast_self_path();
    if (g_reader || !self || g_forgotten != since) return;
    NSTask *t = [NSTask new];
    t.executableURL = [NSURL fileURLWithPath:@(self)];
    t.arguments = @[@READER];
    t.qualityOfService = NSQualityOfServiceUtility;
    NSPipe *in = [NSPipe pipe], *out = [NSPipe pipe];
    t.standardInput = in;
    t.standardOutput = out;
    t.standardError = NSFileHandle.fileHandleWithNullDevice;
    if (![t launchAndReturnError:nil]) return;
    fcntl(in.fileHandleForWriting.fileDescriptor, F_SETNOSIGPIPE, 1);
    g_reader = t;
    g_unread = keys.count;
    g_first_since = CFAbsoluteTimeGetCurrent();
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        // One at a time: what waits in the pipe could fill it up on both ends.
        int copy = dup(out.fileHandleForReading.fileDescriptor);
        FILE *from = copy < 0 ? NULL : fdopen(copy, "r");
        char *line = NULL;
        size_t cap = 0;
        NSUInteger done = 0;
        for (NSString *k in keys) {
            NSString *path = [k substringFromIndex:[k rangeOfString:@":"].location + 1];
            NSData *d = [[path stringByAppendingString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];
            if (!from || write(in.fileHandleForWriting.fileDescriptor, d.bytes, d.length) != (ssize_t)d.length) break;
            ssize_t n = getline(&line, &cap, from);
            if (n <= 0) break;
            NSString *said = [[NSString alloc] initWithBytes:line length:(NSUInteger)(n - 1) encoding:NSUTF8StringEncoding];
            NSRange tab = [said rangeOfString:@"\t"];
            NSString *text = said && tab.location != NSNotFound ? [said substringFromIndex:tab.location + 1] : @"";
            @synchronized (NSApp) {
                if (g_forgotten != since) break;
                g_texts[k] = text;
                // Quitting halfway must not cost all of it.
                if (++done % 25 == 0) save_texts();
            }
            dispatch_async(dispatch_get_main_queue(), ^{ if (g_unread) g_unread--; g_first_since = 0; bloodcast_wake_loop(); });
        }
        free(line);
        if (from) fclose(from);
        [in.fileHandleForWriting closeFile];
        [t terminate];
        @synchronized (NSApp) { if (g_forgotten == since) save_texts(); }
        dispatch_async(dispatch_get_main_queue(), ^{ g_reader = nil; g_unread = 0; g_first_since = 0; bloodcast_wake_loop(); });
    });
}

// How many screenshots are still to be read.
uint64_t bloodcast_texts_unread(void) { return g_unread; }

// Whether the first one takes long. macOS then gets its text recognition ready for a new app, for up to a minute.
uint64_t bloodcast_texts_slow(void) { return g_first_since > 0 && CFAbsoluteTimeGetCurrent() - g_first_since > 3; }

// Stops reading, and forgets every text, also on disk.
void bloodcast_texts_forget(void) {
    [g_reader terminate];
    @synchronized (NSApp) {
        g_forgotten++;
        [g_texts removeAllObjects];
        [NSFileManager.defaultManager removeItemAtPath:cache_path() error:nil];
    }
}

#pragma mark Copied pictures

static NSMutableDictionary<NSNumber *, NSData *> *g_pictures;

static NSSize size_of(NSData *d) {
    CGImageSourceRef s = CGImageSourceCreateWithData((__bridge CFDataRef)d, NULL);
    if (!s) return NSZeroSize;
    NSDictionary *p = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(s, 0, NULL));
    CFRelease(s);
    return NSMakeSize([p[(__bridge id)kCGImagePropertyPixelWidth] doubleValue], [p[(__bridge id)kCGImagePropertyPixelHeight] doubleValue]);
}

static uint64_t id_of(NSData *d) {
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(d.bytes, (CC_LONG)d.length, hash);
    uint64_t id_;
    memcpy(&id_, hash, sizeof id_);
    // Blood counts with a sign when it reads numbers.
    id_ &= INT64_MAX;
    return id_ ?: 1;
}

// Keeps the picture on the clipboard, for a `stamp` just returned by `bloodcast_clipboard_stamp`, when it is at
// most `most` bytes. Writes its number, width, height and bytes. Returns the length, 0 when there is none, or -1
// when the clipboard changed meanwhile. A copied file is no picture, though Finder adds one of its icon.
int64_t bloodcast_clipboard_picture(int64_t stamp, uint64_t most, uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        if ([pb availableTypeFromArray:@[NSPasteboardTypeFileURL]]) return 0;
        NSData *d = [pb dataForType:NSPasteboardTypePNG];
        if (!d) {
            NSData *tiff = [pb dataForType:NSPasteboardTypeTIFF];
            if (tiff && tiff.length < 400000000) d = [[NSBitmapImageRep imageRepWithData:tiff] representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        }
        extern int64_t bloodcast_clipboard_stamp(void);
        if (bloodcast_clipboard_stamp() != stamp) return -1;
        if (!d.length || d.length > most) return 0;
        NSSize size = size_of(d);
        if (size.width < 1 || size.height < 1) return 0;
        if (!g_pictures) g_pictures = [NSMutableDictionary dictionary];
        uint64_t name = id_of(d);
        g_pictures[@(name)] = d;
        return (int64_t)bloodcast_put_text([NSString stringWithFormat:@"%llu\t%.0f\t%.0f\t%lu", name, size.width, size.height, (unsigned long)d.length], out, cap);
    }
}

// Puts a kept picture back on the clipboard. Returns 0 when it is gone.
uint64_t bloodcast_picture_copy(uint64_t name) {
    NSData *d = g_pictures[@(name)];
    if (!d) return 0;
    NSPasteboard *pb = NSPasteboard.generalPasteboard;
    [pb clearContents];
    return [pb setData:d forType:NSPasteboardTypePNG];
}

// Lets go of every picture but those in `keep`, numbers separated by spaces.
void bloodcast_pictures_keep(const uint8_t *keep, size_t len) {
    if (!g_pictures.count) return;
    if ([bloodcast_text_of(keep, len) isEqualToString:@"0"]) { [g_pictures removeAllObjects]; return; }
    NSSet<NSString *> *names = [NSSet setWithArray:[bloodcast_text_of(keep, len) componentsSeparatedByString:@" "]];
    for (NSNumber *n in g_pictures.allKeys) if (![names containsObject:n.stringValue]) [g_pictures removeObjectForKey:n];
}

// The pictures as one block of bytes and back, for the hand-over to a fresh Bloodcast: each with its length first.
NSData *bloodcast_pictures_packed(void) {
    NSMutableData *all = [NSMutableData data];
    for (NSData *d in g_pictures.allValues) {
        uint64_t n = d.length;
        [all appendBytes:&n length:sizeof n];
        [all appendData:d];
    }
    return all;
}
void bloodcast_pictures_unpack(const uint8_t *bytes, size_t len) {
    if (!g_pictures && len) g_pictures = [NSMutableDictionary dictionary];
    while (len > sizeof(uint64_t)) {
        uint64_t n;
        memcpy(&n, bytes, sizeof n);
        if (n == 0) return;
        bytes += sizeof n;
        len -= sizeof n;
        if (n > len) return;
        NSData *d = [NSData dataWithBytes:bytes length:n];
        g_pictures[@(id_of(d))] = d;
        bytes += n;
        len -= n;
    }
}

// Puts a file on the clipboard, and for an image also what is in it, so that it can be pasted as either.
uint64_t bloodcast_file_copy(const uint8_t *path, size_t len) {
    @autoreleasepool {
        NSURL *url = [NSURL fileURLWithPath:bloodcast_text_of(path, len)];
        if (![url checkResourceIsReachableAndReturnError:nil]) return 0;
        NSPasteboardItem *item = [NSPasteboardItem new];
        [item setString:url.absoluteString forType:NSPasteboardTypeFileURL];
        UTType *type = nil;
        [url getResourceValue:&type forKey:NSURLContentTypeKey error:nil];
        if ([type conformsToType:UTTypePNG]) {
            NSData *d = [NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:nil];
            if (d) [item setData:d forType:NSPasteboardTypePNG];
        } else if ([type conformsToType:UTTypeImage]) {
            NSData *d = [[NSImage alloc] initWithContentsOfURL:url].TIFFRepresentation;
            if (d) [item setData:d forType:NSPasteboardTypeTIFF];
        }
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        [pb clearContents];
        return [pb writeObjects:@[item]];
    }
}

#pragma mark Thumbnails

// Finished ones that nobody came for yet, by what was asked for. A null is one that cannot be made.
static NSMutableDictionary<NSString *, id> *g_thumbs;
static NSMutableSet<NSString *> *g_making;

static void fill_thumb(CGImageRef image, double w, double h, double scale, double radius, uint8_t *out) {
    size_t pw = (size_t)lround(w * scale), ph = (size_t)lround(h * scale);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(out, pw, ph, 8, pw * 4, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    if (!c) return;
    double iw = CGImageGetWidth(image), ih = CGImageGetHeight(image), by = MIN(MIN(pw / iw, ph / ih), scale);
    double dw = MAX(1, round(iw * by)), dh = MAX(1, round(ih * by));
    CGRect at = CGRectMake(floor((pw - dw) / 2), floor((ph - dh) / 2), dw, dh);
    CGContextSetInterpolationQuality(c, kCGInterpolationHigh);
    double r = MIN(radius * scale, MIN(dw, dh) / 2);
    CGPathRef round_ = CGPathCreateWithRoundedRect(at, r, r, NULL);
    CGContextSaveGState(c);
    CGContextAddPath(c, round_);
    CGContextClip(c);
    CGContextDrawImage(c, at, image);
    CGContextRestoreGState(c);
    CGPathRelease(round_);
    CGContextRelease(c);
    for (size_t i = 0; i < pw * ph; i++) {
        uint8_t *p = out + i * 4;
        if (p[3] > 0 && p[3] < 255) for (int k = 0; k < 3; k++) p[k] = (uint8_t)MIN(255, (p[k] * 255 + p[3] / 2) / p[3]);
    }
}

// Draws the picture of a file, or of the kept picture `#number`, into a box of `w` x `h` points at `scale`, as
// straight-alpha sRGB RGBA. Returns 1 when it is there, 0 while it is being made, or 2 when there is none.
uint64_t bloodcast_thumb(const uint8_t *name, size_t len, float w, float h, float scale, float radius, uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSString *n = bloodcast_text_of(name, len);
        size_t need = (size_t)lround(w * scale) * (size_t)lround(h * scale) * 4;
        if (!n || need > cap) return 2;
        memset(out, 0, need);
        if ([n hasPrefix:@"#"]) {
            NSData *d = g_pictures[@([n substringFromIndex:1].longLongValue)];
            CGImageSourceRef s = d ? CGImageSourceCreateWithData((__bridge CFDataRef)d, NULL) : NULL;
            CGImageRef i = s ? CGImageSourceCreateThumbnailAtIndex(s, 0, (__bridge CFDictionaryRef)@{(__bridge id)kCGImageSourceCreateThumbnailFromImageAlways: @YES, (__bridge id)kCGImageSourceThumbnailMaxPixelSize: @(MAX(w, h) * scale)}) : NULL;
            if (s) CFRelease(s);
            if (!i) return 2;
            fill_thumb(i, w, h, scale, radius, out);
            CGImageRelease(i);
            return 1;
        }
        NSString *key = [NSString stringWithFormat:@"%.0f %.0f %.1f %@", w, h, scale, n];
        if (!g_thumbs) { g_thumbs = [NSMutableDictionary dictionary]; g_making = [NSMutableSet set]; }
        id done = g_thumbs[key];
        if (done) {
            [g_thumbs removeObjectForKey:key];
            if (done == NSNull.null) return 2;
            fill_thumb((__bridge CGImageRef)done, w, h, scale, radius, out);
            return 1;
        }
        if ([g_making containsObject:key]) return 0;
        [g_making addObject:key];
        QLThumbnailGenerationRequest *ask = [[QLThumbnailGenerationRequest alloc] initWithFileAtURL:[NSURL fileURLWithPath:n] size:CGSizeMake(w, h) scale:scale representationTypes:QLThumbnailGenerationRequestRepresentationTypeThumbnail];
        [QLThumbnailGenerator.sharedGenerator generateBestRepresentationForRequest:ask completionHandler:^(QLThumbnailRepresentation *made, NSError *error) {
            (void)error;
            id image = made.CGImage ? (__bridge id)made.CGImage : NSNull.null;
            dispatch_async(dispatch_get_main_queue(), ^{
                [g_making removeObject:key];
                // Those that scrolled away before they were done are nobody's any more.
                if (g_thumbs.count > 40) [g_thumbs removeAllObjects];
                g_thumbs[key] = image;
                bloodcast_wake_loop();
            });
        }];
        return 0;
    }
}

#pragma mark What a file is

// Lines of a name, a tab and a value about the file at `path`.
uint64_t bloodcast_file_facts(const uint8_t *path, size_t len, uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSString *p = bloodcast_text_of(path, len);
        NSURL *url = [NSURL fileURLWithPath:p];
        NSDictionary *v = [url resourceValuesForKeys:@[NSURLLocalizedTypeDescriptionKey, NSURLFileSizeKey, NSURLIsDirectoryKey, NSURLContentModificationDateKey] error:nil];
        if (!v) return bloodcast_put_text(@"gone\t1", out, cap);
        static NSDateFormatter *when;
        if (!when) {
            when = [NSDateFormatter new];
            when.dateStyle = NSDateFormatterMediumStyle;
            when.timeStyle = NSDateFormatterShortStyle;
            when.doesRelativeDateFormatting = YES;
        }
        NSMutableArray<NSString *> *all = [NSMutableArray array];
        void (^add)(NSString *, NSString *) = ^(NSString *name, NSString *value) { if (value.length) [all addObject:[NSString stringWithFormat:@"%@\t%@", name, [value stringByReplacingOccurrencesOfString:@"\n" withString:@" "]]]; };
        add(@"Where", p.stringByDeletingLastPathComponent.stringByAbbreviatingWithTildeInPath);
        add(@"Kind", v[NSURLLocalizedTypeDescriptionKey]);
        if (![v[NSURLIsDirectoryKey] boolValue]) add(@"Size", [NSByteCountFormatter stringFromByteCount:[v[NSURLFileSizeKey] longLongValue] countStyle:NSByteCountFormatterCountStyleFile]);
        MDItemRef item = MDItemCreateWithURL(NULL, (__bridge CFURLRef)url);
        if (item) {
            NSDictionary *m = CFBridgingRelease(MDItemCopyAttributes(item, (__bridge CFArrayRef)@[(__bridge id)kMDItemPixelWidth, (__bridge id)kMDItemPixelHeight, (__bridge id)kMDItemDurationSeconds, (__bridge id)kMDItemNumberOfPages, (__bridge id)kMDItemLastUsedDate]));
            CFRelease(item);
            if (m[(__bridge id)kMDItemPixelWidth]) add(@"Dimensions", [NSString stringWithFormat:@"%@ × %@", m[(__bridge id)kMDItemPixelWidth], m[(__bridge id)kMDItemPixelHeight]]);
            double s = [m[(__bridge id)kMDItemDurationSeconds] doubleValue];
            if (s >= 1) add(@"Length", s >= 3600 ? [NSString stringWithFormat:@"%d:%02d:%02d", (int)s / 3600, (int)s / 60 % 60, (int)s % 60] : [NSString stringWithFormat:@"%d:%02d", (int)s / 60, (int)s % 60]);
            add(@"Pages", [m[(__bridge id)kMDItemNumberOfPages] stringValue]);
            if (m[(__bridge id)kMDItemLastUsedDate]) add(@"Last opened", [when stringFromDate:m[(__bridge id)kMDItemLastUsedDate]]);
        }
        add(@"Changed", [when stringFromDate:v[NSURLContentModificationDateKey]]);
        return bloodcast_put_text([all componentsJoinedByString:@"\n"], out, cap);
    }
}

// The apps that open the file at `path`, the usual one first: lines of a path, a tab and a name.
uint64_t bloodcast_openers(const uint8_t *path, size_t len, uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSURL *url = [NSURL fileURLWithPath:bloodcast_text_of(path, len)];
        NSURL *usual = [NSWorkspace.sharedWorkspace URLForApplicationToOpenURL:url];
        NSMutableOrderedSet<NSURL *> *apps = [NSMutableOrderedSet orderedSet];
        if (usual) [apps addObject:usual];
        [apps addObjectsFromArray:[NSWorkspace.sharedWorkspace URLsForApplicationsToOpenURL:url]];
        NSMutableArray<NSString *> *all = [NSMutableArray array];
        NSMutableSet<NSString *> *names = [NSMutableSet set];
        for (NSURL *a in apps) {
            NSString *name = [NSFileManager.defaultManager displayNameAtPath:a.path];
            if ([name hasSuffix:@".app"]) name = name.stringByDeletingPathExtension;
            if ([names containsObject:name] || all.count == 9) continue;
            [names addObject:name];
            [all addObject:[NSString stringWithFormat:@"%@\t%@", a.path, name]];
        }
        return bloodcast_put_text([all componentsJoinedByString:@"\n"], out, cap);
    }
}

// Opens the file at `path` in the app at `app`. Returns 0 when either is gone.
uint64_t bloodcast_open_with(const uint8_t *path, size_t len, const uint8_t *app, size_t app_len) {
    NSURL *file = [NSURL fileURLWithPath:bloodcast_text_of(path, len)], *with = [NSURL fileURLWithPath:bloodcast_text_of(app, app_len)];
    if (![file checkResourceIsReachableAndReturnError:nil] || ![with checkResourceIsReachableAndReturnError:nil]) return 0;
    [NSWorkspace.sharedWorkspace openURLs:@[file] withApplicationAtURL:with configuration:NSWorkspaceOpenConfiguration.configuration completionHandler:nil];
    return 1;
}

// Moves the file at `path` to the Trash, from where it can be put back. Returns 0 when that did not work.
uint64_t bloodcast_trash(const uint8_t *path, size_t len) {
    return [NSFileManager.defaultManager trashItemAtURL:[NSURL fileURLWithPath:bloodcast_text_of(path, len)] resultingItemURL:nil error:nil];
}

#pragma mark Quick Look

@interface BloodcastLook : NSObject <QLPreviewPanelDataSource>
@property(nonatomic) NSURL *url;
@end
@implementation BloodcastLook
- (NSInteger)numberOfPreviewItemsInPreviewPanel:(QLPreviewPanel *)p { (void)p; return self.url ? 1 : 0; }
- (id<QLPreviewItem>)previewPanel:(QLPreviewPanel *)p previewItemAtIndex:(NSInteger)i { (void)p; (void)i; return self.url; }
@end

static BloodcastLook *g_look;

// Shows the file at `path` in Quick Look, above the palette, which keeps the keyboard: so the arrows go on to
// the next file, and it follows. An empty path closes it.
void bloodcast_look(const uint8_t *path, size_t len) {
    NSString *p = bloodcast_text_of(path, len);
    if (!p.length) {
        if (g_look && QLPreviewPanel.sharedPreviewPanelExists) {
            QLPreviewPanel.sharedPreviewPanel.dataSource = nil;
            [QLPreviewPanel.sharedPreviewPanel orderOut:nil];
        }
        g_look = nil;
        return;
    }
    if (!g_look) g_look = [BloodcastLook new];
    g_look.url = [NSURL fileURLWithPath:p];
    QLPreviewPanel *panel = QLPreviewPanel.sharedPreviewPanel;
    panel.dataSource = g_look;
    panel.level = bloodcast_palette_window().level + 1;
    panel.hidesOnDeactivate = NO;
    panel.becomesKeyOnlyIfNeeded = YES;
    panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    [panel reloadData];
    if (!panel.visible) [panel orderFront:nil];
}

// Whether Quick Look is on screen: 0 no, for the user can close it with its own button, 1 yes, or 2 yes, but
// another app is in front.
uint64_t bloodcast_looking(void) {
    if (!g_look || !QLPreviewPanel.sharedPreviewPanelExists || !QLPreviewPanel.sharedPreviewPanel.visible) return 0;
    return NSApp.active ? 1 : 2;
}

#pragma mark Who has the keyboard

static NSSet<NSNumber *> *g_above;

// The windows of other apps in front of the palette, such as the Dock's, without the small ones.
static NSSet<NSNumber *> *windows_above(void) {
    NSMutableSet *out = [NSMutableSet new];
    NSArray *all = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenAboveWindow, (CGWindowID)bloodcast_palette_window().windowNumber));
    for (NSDictionary *w in all) {
        CGRect r = CGRectZero;
        CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)w[(__bridge NSString *)kCGWindowBounds], &r);
        if (r.size.width < 200 || r.size.height < 40 || [w[(__bridge NSString *)kCGWindowOwnerPID] intValue] == getpid()) continue;
        [out addObject:w[(__bridge NSString *)kCGWindowNumber]];
    }
    return out;
}

// Goes to the Finder, as a click on another app does, for the self-check.
void bloodcast_leave(void) {
    NSRunningApplication *finder = [NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.finder"].firstObject;
    if (!finder) return;
    [NSApp yieldActivationToApplication:finder];
    [finder activateWithOptions:0];
}

// The palette got the keyboard.
void bloodcast_has_keys(void) { g_above = windows_above(); }

// Where the keyboard went when the palette lost it: 0 nowhere, for macOS takes it for a moment now and then, and Quick
// Look does when it opens slowly; 1 to a window of another app that came in front, such as Spotlight's; or 2 to another
// app or window.
uint64_t bloodcast_keys_went(void) {
    // While menus are searched another app is in front all along.
    uint64_t lent = bloodcast_menus_lent();
    if (lent) return lent == 1 ? 0 : 1;
    if (!NSApp.active || NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier != getpid()) return 2;
    NSWindow *key = NSApp.keyWindow;
    if (key && key != bloodcast_palette_window() && ![key isKindOfClass:QLPreviewPanel.class]) return 2;
    return [windows_above() isSubsetOfSet:g_above ?: NSSet.set] ? 0 : 1;
}
