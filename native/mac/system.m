// System actions that no command line tool does well: volume, media keys, and all apps at once.
#import "shared.h"
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <IOKit/hidsystem/ev_keymap.h>
#include <errno.h>
#include <libproc.h>
#include <mach/mach_time.h>
#include <signal.h>
#include <sys/resource.h>

static AudioObjectID device_for(AudioObjectPropertySelector which) {
    AudioObjectPropertyAddress at = {which, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectID device = kAudioObjectUnknown;
    UInt32 size = sizeof device;
    return AudioObjectGetPropertyData(kAudioObjectSystemObject, &at, 0, NULL, &size, &device) == noErr ? device : kAudioObjectUnknown;
}

// Whether the device is silent, or -1 when it can't be made so.
static int is_mute(AudioObjectID device, AudioObjectPropertyScope scope) {
    AudioObjectPropertyAddress at = {kAudioDevicePropertyMute, scope, kAudioObjectPropertyElementMain};
    UInt32 on = 0, size = sizeof on;
    Boolean may = false;
    if (AudioObjectIsPropertySettable(device, &at, &may) != noErr || !may) return -1;
    return AudioObjectGetPropertyData(device, &at, 0, NULL, &size, &on) == noErr ? on != 0 : -1;
}

static bool set_mute(AudioObjectID device, AudioObjectPropertyScope scope, bool mute) {
    AudioObjectPropertyAddress at = {kAudioDevicePropertyMute, scope, kAudioObjectPropertyElementMain};
    UInt32 on = mute;
    return AudioObjectSetPropertyData(device, &at, 0, NULL, sizeof on, &on) == noErr;
}

// Changes the sound and returns the volume in percent, -1 for silent, or -2 when the device has no such control.
// `what` is 0 to set the volume to `amount`, 1 and 2 to go up and down by it, 3 to mute or go on, and 4 to do
// that with the microphone.
int64_t bloodcast_volume(uint64_t what, uint64_t amount) {
    bool in = what == 4;
    AudioObjectPropertyScope scope = in ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput;
    AudioObjectID device = device_for(in ? kAudioHardwarePropertyDefaultInputDevice : kAudioHardwarePropertyDefaultOutputDevice);
    if (device == kAudioObjectUnknown) return -2;
    int mute = is_mute(device, scope);
    if (what >= 3 && (mute < 0 || !set_mute(device, scope, !mute))) return -2;
    if (what >= 3) mute = !mute;
    AudioObjectPropertyAddress at = {kAudioHardwareServiceDeviceProperty_VirtualMainVolume, scope, kAudioObjectPropertyElementMain};
    Float32 now = 1;
    UInt32 size = sizeof now;
    bool known = AudioObjectGetPropertyData(device, &at, 0, NULL, &size, &now) == noErr;
    if (what < 3) {
        Float32 by = amount / 100.0f, to = what == 0 ? by : what == 1 ? now + by : now - by;
        now = to < 0.005f ? 0 : to > 1 ? 1 : to;
        if (!known || AudioObjectSetPropertyData(device, &at, 0, NULL, sizeof now, &now) != noErr) return -2;
        // Whoever turns it up wants to hear it.
        if (mute == 1 && what != 2 && now > 0) mute = !set_mute(device, scope, false);
    }
    return mute == 1 ? -1 : llround(now * 100);
}

// Presses a media key, which macOS gives to the app that plays: 0 play or pause, 1 next, 2 previous.
uint64_t bloodcast_media(uint64_t which) {
    NSInteger key = which == 0 ? NX_KEYTYPE_PLAY : which == 1 ? NX_KEYTYPE_NEXT : NX_KEYTYPE_PREVIOUS;
    for (int up = 0; up < 2; up++) {
        NSInteger state = up ? NX_KEYUP : NX_KEYDOWN;
        NSEvent *e = [NSEvent otherEventWithType:NSEventTypeSystemDefined location:NSZeroPoint modifierFlags:(NSEventModifierFlags)(state << 8) timestamp:0 windowNumber:0
                                         context:nil subtype:NX_SUBTYPE_AUX_CONTROL_BUTTONS data1:key << 16 | state << 8 data2:-1];
        CGEventPost(kCGSessionEventTap, e.CGEvent);
    }
    return 1;
}

// Hides the other apps (0), shows the hidden ones (1), or asks the others (2) or all (3) to quit, which can still show
// their save sheets. "Others" leaves out the app the palette was opened over. Returns how many there were.
uint64_t bloodcast_all_apps(uint64_t what) {
    uint64_t n = 0;
    pid_t front = (pid_t)bloodcast_target();
    for (NSRunningApplication *app in NSWorkspace.sharedWorkspace.runningApplications) {
        if (app.activationPolicy != NSApplicationActivationPolicyRegular || app.processIdentifier == getpid()) continue;
        if ((what == 0 || what == 2) && app.processIdentifier == front) continue;
        // Finder is part of the desktop. It would only start again.
        if (what >= 2 && [app.bundleIdentifier isEqualToString:@"com.apple.finder"]) continue;
        if (what < 2 && app.hidden != (what == 1)) continue;
        // The first two say no even when they do it.
        if (what == 0) [app hide];
        else if (what == 1) [app unhide];
        else if (![app terminate]) continue;
        n++;
    }
    return n;
}

// Keeps the display on and the Mac awake, or no longer. It ends with Bloodcast.
uint64_t bloodcast_stay_awake(uint64_t on) {
    static id<NSObject> awake;
    if (awake) [NSProcessInfo.processInfo endActivity:awake];
    awake = on ? [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityIdleDisplaySleepDisabled | NSActivityIdleSystemSleepDisabled reason:@"Keep Awake"] : nil;
    return 1;
}

// A Mac that sleeps, or slows down an app without windows, would ring late. The display may go off meanwhile.
void bloodcast_keep_time(uint64_t on) {
    static id<NSObject> timing;
    if (timing) [NSProcessInfo.processInfo endActivity:timing];
    timing = on ? [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated reason:@"Timer"] : nil;
}

static NSColorSampler *g_sampler;
static int64_t g_picked = -2;

bool bloodcast_picks_color(void) { return g_sampler != nil; }

// Lets the user choose a colour with macOS's own magnifier, which needs no permission.
uint64_t bloodcast_pick_color(void) {
    if (g_sampler) return 1;
    g_sampler = [NSColorSampler new];
    // The palette goes away first.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 150 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        [g_sampler showSamplerWithSelectionHandler:^(NSColor *chosen) {
            NSColor *c = [chosen colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            int64_t rgb = c ? llround(c.redComponent * 255) << 16 | llround(c.greenComponent * 255) << 8 | llround(c.blueComponent * 255) : -1;
            dispatch_async(dispatch_get_main_queue(), ^{
                g_picked = rgb;
                g_sampler = nil;
                bloodcast_wake_loop();
            });
        }];
    });
    return 1;
}

// The colour that was chosen since the last call as 0xRRGGBB, -1 when the user gave up, or -2.
int64_t bloodcast_picked_color(void) {
    int64_t rgb = g_picked;
    g_picked = -2;
    return rgb;
}

// Writes the user's own processes, one per line: its number, its parent's, nanoseconds on a processor, bytes of memory
// as Activity Monitor counts them, and the file it runs. Bloodcast itself is left out.
uint64_t bloodcast_processes(uint8_t *out, size_t cap) {
    @autoreleasepool {
        mach_timebase_info_data_t base;
        mach_timebase_info(&base);
        // Some more may start in between.
        int room = proc_listpids(PROC_UID_ONLY, getuid(), NULL, 0) + 64 * (int)sizeof(pid_t);
        NSMutableData *pids = [NSMutableData dataWithLength:(NSUInteger)room];
        int count = proc_listpids(PROC_UID_ONLY, getuid(), pids.mutableBytes, room) / (int)sizeof(pid_t);
        NSMutableString *all = [NSMutableString string];
        for (int i = 0; i < count; i++) {
            pid_t pid = ((const pid_t *)pids.bytes)[i];
            char path[PROC_PIDPATHINFO_MAXSIZE];
            struct proc_bsdshortinfo info;
            struct rusage_info_v0 used;
            if (pid <= 1 || pid == getpid() || proc_pidpath(pid, path, sizeof path) <= 0 || strpbrk(path, "\t\n")) continue;
            if (proc_pidinfo(pid, PROC_PIDT_SHORTBSDINFO, 0, &info, sizeof info) != sizeof info || proc_pid_rusage(pid, RUSAGE_INFO_V0, (rusage_info_t *)&used)) continue;
            NSString *file = @(path);
            if (file) [all appendFormat:@"%d\t%u\t%llu\t%llu\t%@\n", pid, info.pbsi_ppid, (used.ri_user_time + used.ri_system_time) * base.numer / base.denom, used.ri_phys_footprint, file];
        }
        return bloodcast_put_text(all, out, cap);
    }
}

// Ends a process, with `force` at once, if it still runs the file it was listed with. Returns 1, or 0 when it is gone
// already, or 2 when macOS does not allow it.
uint64_t bloodcast_stop_process(int64_t pid, uint64_t force, const uint8_t *path, size_t len) {
    char now[PROC_PIDPATHINFO_MAXSIZE];
    if (pid <= 1 || proc_pidpath((pid_t)pid, now, sizeof now) <= 0 || strlen(now) != len || memcmp(now, path, len)) return 0;
    return kill((pid_t)pid, force ? SIGKILL : SIGTERM) == 0 ? 1 : errno == ESRCH ? 0 : 2;
}
