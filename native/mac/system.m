// System actions that no command line tool does well: volume, media keys, and all apps at once.
#import "shared.h"
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <IOKit/hidsystem/ev_keymap.h>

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
