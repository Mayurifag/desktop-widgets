#include "desktop.h"
#include <CoreServices/CoreServices.h>
#include <IOKit/ps/IOPowerSources.h>
#include <cairo-quartz.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include "preview.h"

extern id const NSWindowDidChangeOcclusionStateNotification;
extern id const NSApplicationDidChangeScreenParametersNotification;
extern id const NSWorkspaceScreensDidSleepNotification;
extern id const NSWorkspaceScreensDidWakeNotification;
extern id const NSWorkspaceSessionDidResignActiveNotification;
extern id const NSWorkspaceSessionDidBecomeActiveNotification;

#define SEND(type, ...) ((type(*)(id, SEL __VA_OPT__(, ) __VA_ARGS__))objc_msgSend)
#define SEL_OF(s) sel_registerName(s)
#define GET(obj, name) SEND(id)((id)(obj), SEL_OF(name))
#define CLASS(name) ((id)objc_getClass(name))

enum {
    NONACTIVATING = 1 << 7,
    ALL_SPACES = 1,
    STATIONARY = 16,
    IGNORES_CYCLE = 64,
    VISIBLE = 2,
    BUFFERED = 2,
    ACCESSORY = 1,
    TRACK_POINTER = 1 | 2 | 0x80 | 0x200
};
extern Widget terminal_widget;
static id panel, view, sheet, sheet_view;
static GPtrArray *shortcuts;
static int viewport, sheet_height;
static CGRect sheet_frame;
static gboolean sleeping, inactive, showing;
static CFRunLoopTimerRef timer;
static CFRunLoopSourceRef power_source;
static FSEventStreamRef files;

gboolean monitoring_repositories(void) { return files != NULL; }

static void draw(id self, SEL selector, CGRect dirty) {
    (void)selector;
    (void)dirty;
    gboolean is_sheet = self == sheet_view;
    if (!is_sheet && !showing) return;
    int height = is_sheet ? sheet_height : viewport;
    id graphics = GET(CLASS("NSGraphicsContext"), "currentContext");
    CGContextRef context = SEND(CGContextRef)(graphics, SEL_OF("CGContext"));
    CGContextSaveGState(context);
    CGContextClearRect(context, CGRectMake(0, 0, WIDTH, height));
    CGContextTranslateCTM(context, 0, height);
    CGContextScaleCTM(context, 1, -1);
    if (CGContextConvertSizeToDeviceSpace(context, CGSizeMake(1, 0)).width > 1)
        CGContextSetShouldSmoothFonts(context, false);
    CGContextSetShouldSubpixelPositionFonts(context, true);
    CGContextSetShouldSubpixelQuantizeFonts(context, false);
    cairo_surface_t *surface = cairo_quartz_surface_create_for_cg_context(context, WIDTH, (unsigned)height);
    cairo_t *cr = cairo_create(surface);
    Hover hover = {};
    if (is_sheet) render_sheet(cr, shortcuts);
    else hover = render(cr, viewport);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    CGContextRestoreGState(context);
    if (!is_sheet) preview_stream(panel, hover, power.known && power.ac);
}

void redraw(void) {
    if (showing) SEND(void, BOOL)(view, SEL_OF("setNeedsDisplay:"), YES);
}

static void mouse(id self, SEL selector, id event) {
    (void)self;
    if (selector == SEL_OF("mouseExited:")) {
        dismiss_preview();
        pointer(-1, -1, FALSE);
    } else if (selector == SEL_OF("scrollWheel:")) {
        CGPoint p = SEND(CGPoint)(event, SEL_OF("locationInWindow"));
        pointer(p.x, viewport - p.y, FALSE);
        double delta = SEND(double)(event, SEL_OF("scrollingDeltaY"));
        scroll_by(-delta * (SEND(BOOL)(event, SEL_OF("hasPreciseScrollingDeltas")) ? 1 : 18));
    } else {
        CGPoint p = SEND(CGPoint)(event, SEL_OF("locationInWindow"));
        gboolean click = selector == SEL_OF("mouseDown:");
        pointer(p.x, viewport - p.y, click);
        if (click) {
            dismiss_preview();
            pointer(-1, -1, FALSE);
        }
    }
}

static BOOL accept(id self, SEL selector, id event) {
    (void)self;
    (void)selector;
    (void)event;
    return YES;
}

static void deliver(void *request) { complete(request); }

void post_result(Request *request) { dispatch_async_f(dispatch_get_main_queue(), request, deliver); }

static void elapsed(CFRunLoopTimerRef source, void *data) {
    (void)source;
    (void)data;
    tick();
}

void arm_timer(int milliseconds) {
    if (timer) {
        CFRunLoopTimerInvalidate(timer);
        CFRelease(timer);
        timer = NULL;
    }
    if (!milliseconds) return;
    timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + milliseconds / 1000., 0, 0, 0, elapsed, NULL);
    CFRunLoopTimerSetTolerance(timer, .2);
    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
}

static void power_event(void *data) {
    (void)data;
    power_changed();
}

static const char *standard(const char *path) { return g_str_has_prefix(path, "/private/var/") ? path + 8 : path; }

static void file_event(ConstFSEventStreamRef stream, void *data, size_t count, void *paths,
                       const FSEventStreamEventFlags flags[], const FSEventStreamEventId ids[]) {
    (void)stream;
    (void)data;
    (void)ids;
    const char *base = standard(code_dir), *chez = standard(chezmoi_dir);
    size_t len = strlen(base);
    for (size_t i = 0; i < count; i++) {
        const char *path = standard(((char **)paths)[i]);
        if (flags[i] &
            (kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagRootChanged |
             kFSEventStreamEventFlagEventIdsWrapped | kFSEventStreamEventFlagMount | kFSEventStreamEventFlagUnmount)) {
            repository_changed(NULL);
            return;
        }
        if (*chez && g_str_has_prefix(path, chez)) repository_changed("chezmoi");
        else if (g_str_has_prefix(path, base) && path[len] == '/' && path[len + 1]) {
            const char *start = path + len + 1;
            g_autofree char *name = g_strndup(start, strcspn(start, "/"));
            if (*name != '.') repository_changed(name);
        } else repository_changed(NULL);
    }
}

static void watch(void) {
    if (needs_power) power_source = IOPSNotificationCreateRunLoopSource(power_event, NULL);
    if (power_source) CFRunLoopAddSource(CFRunLoopGetMain(), power_source, kCFRunLoopCommonModes);
    if (!repositories_enabled()) return;
    CFMutableArrayRef roots = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    const char *paths[] = {code_dir, chezmoi_dir};
    for (size_t i = 0; i < G_N_ELEMENTS(paths); i++) {
        if (*paths[i] != '/') continue;
        CFStringRef root = CFStringCreateWithCString(NULL, paths[i], kCFStringEncodingUTF8);
        if (root) {
            CFArrayAppendValue(roots, root);
            CFRelease(root);
        }
    }
    if (CFArrayGetCount(roots))
        files = FSEventStreamCreate(NULL, file_event, NULL, roots, kFSEventStreamEventIdSinceNow, 4,
                                    kFSEventStreamCreateFlagWatchRoot);
    CFRelease(roots);
    if (files) {
        FSEventStreamSetDispatchQueue(files, dispatch_get_main_queue());
        if (!FSEventStreamStart(files)) {
            FSEventStreamInvalidate(files);
            FSEventStreamRelease(files);
            files = NULL;
        }
    }
}

static void unwatch(void) {
    if (power_source) {
        CFRunLoopSourceInvalidate(power_source);
        CFRelease(power_source);
        power_source = NULL;
    }
    if (files) {
        FSEventStreamStop(files);
        FSEventStreamInvalidate(files);
        FSEventStreamRelease(files);
        files = NULL;
    }
}

static CGRect frame_for_screen(void) {
    id screens = GET(CLASS("NSScreen"), "screens");
    unsigned long count = SEND(unsigned long)(screens, SEL_OF("count"));
    if (!count) return CGRectZero;
    unsigned long index =
        placement.monitor > 0 && (unsigned long)placement.monitor <= count ? (unsigned long)placement.monitor - 1 : 0;
    id screen = SEND(id, unsigned long)(screens, SEL_OF("objectAtIndex:"), index);
    CGRect area = SEND(CGRect)(screen, SEL_OF("visibleFrame"));
    Placement p = fit_placement((int)area.size.width, (int)area.size.height);
    viewport = (int)area.size.height - p.top - p.bottom_margin;
    gboolean separate = sheet_height && sheet_height <= viewport && area.size.width >= 2 * (WIDTH + p.inset) + 8;
    terminal_widget.rows = separate ? NULL : shortcuts;
    sheet_frame = separate ? CGRectMake(p.right ? area.origin.x + p.inset : CGRectGetMaxX(area) - WIDTH - p.inset,
                                        area.origin.y + p.bottom_margin, WIDTH, sheet_height)
                           : CGRectZero;
    return CGRectMake(p.right ? CGRectGetMaxX(area) - WIDTH - p.inset : area.origin.x + p.inset,
                      area.origin.y + p.bottom_margin, WIDTH, viewport);
}

static void place_sheet(void) {
    if (!sheet) return;
    if (CGRectIsEmpty(sheet_frame)) SEND(void, id)(sheet, SEL_OF("orderOut:"), nil);
    else {
        SEND(void, CGRect, BOOL)(sheet, SEL_OF("setFrame:display:"), sheet_frame, YES);
        SEND(void)(sheet, SEL_OF("orderFrontRegardless"));
    }
}

static void update_visibility(id self, SEL selector, id note) {
    (void)self;
    (void)selector;
    id name = GET(note, "name");
    if (name == NSApplicationDidChangeScreenParametersNotification) {
        CGRect frame = frame_for_screen();
        if (!CGRectIsEmpty(frame)) {
            SEND(void, CGRect, BOOL)(panel, SEL_OF("setFrame:display:"), frame, YES);
            place_sheet();
            redraw();
        }
    }
    if (name == NSWorkspaceScreensDidSleepNotification) sleeping = TRUE;
    if (name == NSWorkspaceScreensDidWakeNotification) sleeping = FALSE;
    if (name == NSWorkspaceSessionDidResignActiveNotification) inactive = TRUE;
    if (name == NSWorkspaceSessionDidBecomeActiveNotification) inactive = FALSE;
    gboolean show = !sleeping && !inactive && (SEND(unsigned long)(panel, SEL_OF("occlusionState")) & VISIBLE);
    if (showing == show) return;
    showing = show;
    if (show) watch();
    visibility(show);
    if (!show) {
        preview_stream(panel, (Hover){}, false);
        pointer(-1, -1, FALSE);
        unwatch();
    }
}

static id desktop_panel(CGRect frame) {
    id window = SEND(id, CGRect, unsigned long, unsigned long,
                     BOOL)(GET(CLASS("NSPanel"), "alloc"), SEL_OF("initWithContentRect:styleMask:backing:defer:"),
                           frame, NONACTIVATING, BUFFERED, NO);
    SEND(void, BOOL)(window, SEL_OF("setHidesOnDeactivate:"), NO);
    SEND(void, BOOL)(window, SEL_OF("setOpaque:"), NO);
    SEND(void, BOOL)(window, SEL_OF("setHasShadow:"), NO);
    SEND(void, id)(window, SEL_OF("setBackgroundColor:"), GET(CLASS("NSColor"), "clearColor"));
    SEND(void, long)(window, SEL_OF("setLevel:"), CGWindowLevelForKey(kCGDesktopIconWindowLevelKey) + 1);
    SEND(void, unsigned long)(window, SEL_OF("setCollectionBehavior:"), ALL_SPACES | STATIONARY | IGNORES_CYCLE);
    return window;
}

static void observe(id center, id name, id object) {
    SEND(void, id, SEL, id, id)(center, SEL_OF("addObserver:selector:name:object:"), view, SEL_OF("updateVisibility:"),
                                name, object);
}

int main(void) {
    id pool = GET(CLASS("NSAutoreleasePool"), "new");
    id app = GET(CLASS("NSApplication"), "sharedApplication");
    SEND(BOOL, long)(app, SEL_OF("setActivationPolicy:"), ACCESSORY);
    g_autofree char *path = g_strdup_printf("%s/.local/bin:/opt/homebrew/bin:%s", g_get_home_dir(), g_getenv("PATH"));
    g_setenv("PATH", path, TRUE);
    desktop_init();
    shortcuts = terminal_widget.rows;
    sheet_height = render_sheet(NULL, shortcuts);
    CGRect frame = frame_for_screen();
    if (CGRectIsEmpty(frame)) return 1;
    panel = desktop_panel(frame);
    if (!panel) return 1;
    Class cls = objc_allocateClassPair(objc_getClass("NSView"), "DesktopWidgetView", 0);
    class_addMethod(cls, SEL_OF("drawRect:"), (IMP)draw, "v@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    class_addMethod(cls, SEL_OF("acceptsFirstMouse:"), (IMP)accept, "B@:@");
    class_addMethod(cls, SEL_OF("updateVisibility:"), (IMP)update_visibility, "v@:@");
    const char *events[] = {"mouseDown:", "mouseMoved:", "mouseEntered:", "mouseExited:", "scrollWheel:"};
    for (size_t i = 0; i < G_N_ELEMENTS(events); i++)
        class_addMethod(cls, SEL_OF(events[i]), (IMP)mouse, "v@:@");
    objc_registerClassPair(cls);
    view = SEND(id, CGRect)(GET(cls, "alloc"), SEL_OF("initWithFrame:"), CGRectMake(0, 0, WIDTH, viewport));
    SEND(void, id)(panel, SEL_OF("setContentView:"), view);
    if (sheet_height) {
        CGRect bounds = CGRectMake(0, 0, WIDTH, sheet_height);
        sheet = desktop_panel(bounds);
        if (!sheet) return 1;
        sheet_view = SEND(id, CGRect)(GET(cls, "alloc"), SEL_OF("initWithFrame:"), bounds);
        SEND(void, BOOL)(sheet, SEL_OF("setIgnoresMouseEvents:"), YES);
        SEND(void, id)(sheet, SEL_OF("setContentView:"), sheet_view);
        place_sheet();
    }
    id tracking = SEND(id, CGRect, unsigned long, id, id)(GET(CLASS("NSTrackingArea"), "alloc"),
                                                          SEL_OF("initWithRect:options:owner:userInfo:"), CGRectZero,
                                                          TRACK_POINTER, view, nil);
    SEND(void, id)(view, SEL_OF("addTrackingArea:"), tracking);
    SEND(void)(tracking, SEL_OF("release"));
    sleeping = CGDisplayIsAsleep(CGMainDisplayID());
    observe(GET(CLASS("NSNotificationCenter"), "defaultCenter"), NSWindowDidChangeOcclusionStateNotification, panel);
    observe(GET(CLASS("NSNotificationCenter"), "defaultCenter"), NSApplicationDidChangeScreenParametersNotification,
            nil);
    id center = GET(GET(CLASS("NSWorkspace"), "sharedWorkspace"), "notificationCenter");
    observe(center, NSWorkspaceScreensDidSleepNotification, nil);
    observe(center, NSWorkspaceScreensDidWakeNotification, nil);
    observe(center, NSWorkspaceSessionDidResignActiveNotification, nil);
    observe(center, NSWorkspaceSessionDidBecomeActiveNotification, nil);
    SEND(void)(panel, SEL_OF("orderFrontRegardless"));
    update_visibility(nil, NULL, nil);
    SEND(void)(pool, SEL_OF("drain"));
    SEND(void)(app, SEL_OF("run"));
    return 0;
}
