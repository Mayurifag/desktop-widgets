#import <AppKit/AppKit.h>
#import <AVFoundation/AVFoundation.h>
#include "preview.h"

static const int previewWidth = 960;

static NSPanel *panel;
static NSImageView *still;
static AVPlayerLayer *videoLayer;
static NSTimer *audioTimer;
static NSMutableDictionary<NSString *, NSTask *> *lookups;
static NSMutableDictionary<NSString *, NSURL *> *playlists;
static NSArray<NSString *> *visible;
static NSMutableArray<NSString *> *pending;
static NSURLSessionDataTask *download;
static NSCache<NSString *, NSImage *> *images;
static NSString *channel;
static NSUInteger generation;
static BOOL waiting;

void open_twitch(const char *url) {
    const char *browser[] = {"/usr/bin/open", url, NULL};
    const char *player[] = {"s", url, NULL};
    BOOL control = (NSApp.currentEvent.modifierFlags & NSEventModifierFlagControl) != 0;
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) child = g_subprocess_newv(control ? player : browser, G_SUBPROCESS_FLAGS_NONE, &error);
    if (error) g_warning("Cannot open Twitch: %s", error->message);
}

static void stop_video(void) {
    waiting = NO;
    [audioTimer invalidate];
    audioTimer = nil;
    if (channel && videoLayer.player.currentItem.error) [playlists removeObjectForKey:channel];
    [videoLayer.player pause];
    [videoLayer.player replaceCurrentItemWithPlayerItem:nil];
    [videoLayer removeFromSuperlayer];
    videoLayer = nil;
    if (!still.image) [panel orderOut:nil];
}

void dismiss_preview(void) {
    if (!channel) return;
    generation++;
    [download cancel];
    download = nil;
    [panel orderOut:nil];
    stop_video();
    channel = nil;
    still.image = nil;
}

static void update_audio(void) {
    BOOL muted = !(NSEvent.modifierFlags & NSEventModifierFlagControl);
    if (videoLayer.player.muted != muted) videoLayer.player.muted = muted;
}

static void play(NSURL *url) {
    waiting = NO;
    AVPlayerItem *item = [AVPlayerItem playerItemWithURL:url];
    item.preferredForwardBufferDuration = 2;
    AVPlayer *player = [AVPlayer playerWithPlayerItem:item];
    player.preventsDisplaySleepDuringVideoPlayback = NO;
    videoLayer = [AVPlayerLayer playerLayerWithPlayer:player];
    update_audio();
    audioTimer = [NSTimer scheduledTimerWithTimeInterval:0.05
                                                 repeats:YES
                                                   block:^(NSTimer *timer) {
                                                     (void)timer;
                                                     update_audio();
                                                   }];
    videoLayer.frame = still.bounds;
    videoLayer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
    videoLayer.zPosition = 1;
    [still.layer addSublayer:videoLayer];
    if (!panel.visible) [panel orderFront:nil];
    [player play];
    NSUInteger token = generation;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
      if (token == generation && !videoLayer.readyForDisplay) stop_video();
    });
}

static void prepare_next(void);

static void resolve(NSString *login) {
    if (lookups[login] || playlists[login]) return;
    g_autofree char *path = g_find_program_in_path("streamlink");
    if (!path) return;
    NSPipe *pipe = [NSPipe pipe];
    NSTask *resolver = [NSTask new];
    resolver.executableURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
    resolver.arguments = @[
        @"--no-config", @"--no-plugin-sideloading", @"--http-timeout", @"4", @"--stream-url", @"--stream-types", @"hls",
        [@"https://www.twitch.tv/" stringByAppendingString:login], @"480p30,480p,480p60,360p30,360p,160p30,160p"
    ];
    resolver.standardOutput = pipe;
    resolver.standardError = NSFileHandle.fileHandleWithNullDevice;
    resolver.standardInput = NSFileHandle.fileHandleWithNullDevice;
    resolver.terminationHandler = ^(NSTask *task) {
      NSData *data = [pipe.fileHandleForReading readDataToEndOfFile];
      NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
      NSURL *url =
          [NSURL URLWithString:[text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]];
      dispatch_async(dispatch_get_main_queue(), ^{
        if (task != lookups[login]) return;
        [lookups removeObjectForKey:login];
        if (!task.terminationStatus && [url.scheme isEqualToString:@"https"] && [url.host hasSuffix:@".ttvnw.net"] &&
            [url.pathExtension isEqualToString:@"m3u8"]) {
            playlists[login] = url;
            if (waiting && [channel isEqualToString:login]) play(url);
            __weak NSURL *cached = url;
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
              if (!cached || playlists[login] != cached) return;
              [playlists removeObjectForKey:login];
              if ([visible containsObject:login]) {
                  [pending addObject:login];
                  prepare_next();
              }
            });
        }
        prepare_next();
      });
    };
    if (![resolver launchAndReturnError:nil]) return;
    lookups[login] = resolver;
    __weak NSTask *task = resolver;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
      if (task.running) [task terminate];
    });
}

static void prepare_next(void) {
    while (pending.count && lookups.count < 2) {
        NSString *login = pending.firstObject;
        [pending removeObjectAtIndex:0];
        resolve(login);
    }
}

static void prepare_streams(NSArray<NSString *> *names) {
    if ([visible isEqualToArray:names]) return;
    visible = names;
    pending = nil;
    for (NSString *login in lookups.allKeys) {
        if ([names containsObject:login]) continue;
        if (lookups[login].running) [lookups[login] terminate];
        [lookups removeObjectForKey:login];
    }
    if (!names.count) return;
    if (!lookups) {
        lookups = [NSMutableDictionary new];
        playlists = [NSMutableDictionary new];
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 350 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
      if (visible != names) return;
      pending = [names mutableCopy];
      prepare_next();
    });
}

static void load_image(void) {
    still.image = [images objectForKey:channel];
    if (still.image) {
        [panel orderFront:nil];
        return;
    }
    NSString *path = [NSString stringWithFormat:@"https://static-cdn.jtvnw.net/previews-ttv/live_user_%@-%dx%d.jpg",
                                                channel, previewWidth, previewWidth * 9 / 16];
    NSURLRequest *request = [NSURLRequest requestWithURL:[NSURL URLWithString:path]
                                             cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                         timeoutInterval:5];
    NSUInteger token = generation;
    download = [NSURLSession.sharedSession
        dataTaskWithRequest:request
          completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
            if (error || ((NSHTTPURLResponse *)response).statusCode != 200) return;
            NSImage *image = [[NSImage alloc] initWithData:data];
            if (!image.valid) return;
            dispatch_async(dispatch_get_main_queue(), ^{
              if (token != generation) return;
              download = nil;
              NSString *key = channel;
              [images setObject:image forKey:key];
              __weak NSImage *cached = image;
              dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
                if ([images objectForKey:key] == cached) [images removeObjectForKey:key];
              });
              still.image = image;
              [panel orderFront:nil];
            });
          }];
    [download resume];
}

void preview_stream(id parent, Hover hover, bool enabled) {
    NSWindow *owner = parent;
    NSScreen *screen = owner.screen;
    NSRect area = screen.visibleFrame, frame = owner.frame;
    CGFloat left = NSMinX(frame) - NSMinX(area) - 8, right = NSMaxX(area) - NSMaxX(frame) - 8;
    CGFloat space = MIN(MAX(left, right), NSHeight(area) * 16 / 9);
    if (!enabled || !screen || space < 320) {
        prepare_streams(@[]);
        dismiss_preview();
        return;
    }
    NSMutableArray *names = [NSMutableArray array];
    for (size_t i = 0; i < G_N_ELEMENTS(hover.visible) && hover.visible[i]; i++)
        [names addObject:[NSString stringWithUTF8String:hover.visible[i]].lastPathComponent];
    prepare_streams(names);
    if (!hover.url) {
        dismiss_preview();
        return;
    }
    NSString *login = [NSString stringWithUTF8String:hover.url].lastPathComponent;
    CGFloat w = floor(MIN(space, previewWidth) / 16) * 16, h = w * 9 / 16;
    CGFloat x = right >= w ? NSMaxX(frame) + 8 : NSMinX(frame) - w - 8;
    CGFloat top = NSMaxY(frame) - hover.y + h / 2;
    NSRect rect = NSMakeRect(x, MAX(NSMinY(area), MIN(top, NSMaxY(area)) - h), w, h);
    if ([channel isEqualToString:login]) {
        if (!NSEqualRects(panel.frame, rect)) [panel setFrame:rect display:YES];
        return;
    }
    dismiss_preview();
    if (!panel) {
        images = [NSCache new];
        images.countLimit = 12;
        panel = [[NSPanel alloc] initWithContentRect:rect
                                           styleMask:NSWindowStyleMaskNonactivatingPanel
                                             backing:NSBackingStoreBuffered
                                               defer:YES];
        panel.ignoresMouseEvents = YES;
        panel.animationBehavior = NSWindowAnimationBehaviorNone;
        panel.hidesOnDeactivate = NO;
        panel.collectionBehavior = owner.collectionBehavior;
        panel.level = owner.level;
        panel.opaque = NO;
        panel.backgroundColor = NSColor.clearColor;
        still = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
        still.imageScaling = NSImageScaleProportionallyUpOrDown;
        still.wantsLayer = YES;
        still.layer.cornerRadius = 8;
        still.layer.masksToBounds = YES;
        panel.contentView = still;
    }
    [panel setFrame:rect display:NO];
    channel = login;
    NSUInteger token = generation;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
      if (token != generation) return;
      load_image();
      if (playlists[login]) play(playlists[login]);
      else {
          waiting = YES;
          resolve(login);
      }
    });
}
