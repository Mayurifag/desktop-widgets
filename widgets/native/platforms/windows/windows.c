#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <devguid.h>
#include <dwmapi.h>
#include <psapi.h>
#include <setupapi.h>
#include <tlhelp32.h>
#include <wtsapi32.h>
#include "desktop.h"

static HWND window;
static double scale;
static int width, height;
static gboolean locked, asleep, showing;
static const GUID display_status = {0x2b84c20e, 0xad23, 0x4ddf, {0x93, 0xdb, 0x05, 0xff, 0xbd, 0x7e, 0xfc, 0xa5}};
enum { RESULT = WM_APP + 1, CHECK, REFRESH_TIMER = 1 };

gboolean monitoring_repositories(void) { return FALSE; }

Power power_status(void) {
    SYSTEM_POWER_STATUS status;
    Power p = {.minutes = -1, .percent = -1};
    if (!GetSystemPowerStatus(&status)) return p;
    if (status.BatteryFlag == 128) {
        p.known = p.ac = TRUE;
    } else if (status.BatteryLifePercent <= 100 && status.ACLineStatus <= 1) {
        p.known = TRUE;
        p.ac = status.ACLineStatus;
        p.percent = status.BatteryLifePercent;
        if (status.BatteryLifeTime != MAXDWORD) p.minutes = (int)(status.BatteryLifeTime / 60);
    }
    return p;
}

static guint64 ticks(FILETIME t) { return ((guint64)t.dwHighDateTime << 32) | t.dwLowDateTime; }

gboolean snapshot(Snapshot *s) {
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return FALSE;
    s->idle = ticks(idle);
    s->total = ticks(kernel) + ticks(user);
    s->seconds_per_tick = 1e-7;
    MEMORYSTATUSEX memory = {.dwLength = sizeof memory};
    if (GlobalMemoryStatusEx(&memory)) {
        s->ram = memory.ullTotalPhys;
        s->used = s->ram - memory.ullAvailPhys;
    }
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE) return FALSE;
    PROCESSENTRY32W entry = {.dwSize = sizeof entry};
    for (BOOL ok = Process32FirstW(list, &entry); ok; ok = Process32NextW(list, &entry)) {
        if (!entry.th32ProcessID) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        FILETIME birth, exit_time;
        if (GetProcessTimes(process, &birth, &exit_time, &kernel, &user)) {
            Process p = {.pid = entry.th32ProcessID, .birth = ticks(birth), .ticks = ticks(kernel) + ticks(user)};
            PROCESS_MEMORY_COUNTERS counters;
            if (GetProcessMemoryInfo(process, &counters, sizeof counters)) p.memory = counters.WorkingSetSize;
            p.name = g_utf16_to_utf8(entry.szExeFile, -1, NULL, NULL, NULL);
            if (p.name) g_array_append_val(s->list, p);
        }
        CloseHandle(process);
    }
    CloseHandle(list);
    return TRUE;
}

gboolean proxy_running(gboolean *known) {
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE) return FALSE;
    PROCESSENTRY32W entry = {.dwSize = sizeof entry};
    gboolean found = FALSE;
    *known = Process32FirstW(list, &entry);
    if (*known) do {
            if (!_wcsicmp(entry.szExeFile, L"sing-box.exe")) {
                found = TRUE;
                break;
            }
        } while (Process32NextW(list, &entry));
    CloseHandle(list);
    return found;
}

static void bluetooth(GPtrArray *rows) {
    static const DEVPROPKEY capacity = {{0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}},
                                        2};
    HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_BLUETOOTH, NULL, NULL, DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE) return;
    SP_DEVINFO_DATA info = {.cbSize = sizeof info};
    gboolean heading = FALSE;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devices, i, &info); i++) {
        DEVPROPTYPE type;
        BYTE level;
        if (!SetupDiGetDevicePropertyW(devices, &info, &capacity, &type, &level, 1, NULL, 0) ||
            type != DEVPROP_TYPE_BYTE || level >= 100)
            continue;
        WCHAR label[256] = {0};
        if (!SetupDiGetDeviceRegistryPropertyW(devices, &info, SPDRP_FRIENDLYNAME, NULL, (BYTE *)label,
                                               sizeof label - sizeof *label, NULL))
            wcscpy(label, L"Bluetooth device");
        if (!heading) row(rows, "Bluetooth batteries", NULL);
        heading = TRUE;
        g_autofree char *name = g_utf16_to_utf8(label, -1, NULL, NULL, NULL);
        g_autofree char *value = g_strdup_printf("%u%%", level);
        row(rows, name ? name : "Bluetooth device", value);
    }
    SetupDiDestroyDeviceInfoList(devices);
}

void sensors(Request *request) {
    GPtrArray *rows = request->rows;
    row(rows, "System", NULL);
    bluetooth(rows);
    g_autofree gunichar2 *home = g_utf8_to_utf16(g_get_home_dir(), -1, NULL, NULL, NULL);
    ULARGE_INTEGER available = {0}, total = {0};
    if (home) GetDiskFreeSpaceExW(home, &available, &total, NULL);
    row(rows, total.QuadPart && available.QuadPart < 26843545600ULL ? "Low disk space" : "Disk space", NULL);
    disk(rows, "Home", available.QuadPart, total.QuadPart);
    const char *path = g_getenv("SD_MOUNT");
    if (path && *path) {
        g_autofree gunichar2 *sd = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
        if (sd && GetDiskFreeSpaceExW(sd, &available, &total, NULL))
            disk(rows, "SD card", available.QuadPart, total.QuadPart);
        else disk(rows, "SD card", 0, 0);
    }
}

static gboolean exposed(void) {
    if (locked || asleep || !IsWindowVisible(window) || IsIconic(window)) return FALSE;
    RECT rect;
    if (!GetWindowRect(window, &rect)) return FALSE;
    HRGN visible = CreateRectRgnIndirect(&rect);
    HRGN cover = CreateRectRgn(0, 0, 0, 0);
    gboolean result = TRUE;
    for (HWND w = GetTopWindow(NULL); w && w != window; w = GetWindow(w, GW_HWNDNEXT)) {
        if (!IsWindowVisible(w) || IsIconic(w) || w == GetShellWindow()) continue;
        if (GetWindowLongPtrW(w, GWL_EXSTYLE) & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) continue;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
        if (cloaked) continue;
        WCHAR name[64] = {0};
        GetClassNameW(w, name, G_N_ELEMENTS(name));
        if (!wcscmp(name, L"WorkerW") || !wcscmp(name, L"Progman")) continue;
        if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof rect))) continue;
        SetRectRgn(cover, rect.left, rect.top, rect.right, rect.bottom);
        if (CombineRgn(visible, visible, cover, RGN_DIFF) == NULLREGION) {
            result = FALSE;
            break;
        }
    }
    DeleteObject(cover);
    DeleteObject(visible);
    return result;
}

static void check_visibility(void) {
    showing = exposed();
    visibility(showing);
}

static void CALLBACK changed(HWINEVENTHOOK hook, DWORD event, HWND w, LONG object, LONG child, DWORD thread,
                             DWORD time) {
    (void)hook;
    (void)event;
    (void)thread;
    (void)time;
    if (locked || asleep || object != OBJID_WINDOW || child || !w || GetAncestor(w, GA_ROOT) != w) return;
    SetTimer(window, CHECK, 120, NULL);
}

void post_result(Request *request) { PostMessageW(window, RESULT, 0, (LPARAM)request); }

void arm_timer(int ms) {
    KillTimer(window, REFRESH_TIMER);
    if (ms > 0) SetTimer(window, REFRESH_TIMER, (UINT)ms, NULL);
}

void redraw(void) {
    if (showing) InvalidateRect(window, NULL, FALSE);
}

static void paint(void) {
    BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
                                     .biWidth = width,
                                     .biHeight = -height,
                                     .biPlanes = 1,
                                     .biBitCount = 32,
                                     .biCompression = BI_RGB}};
    HDC dc = CreateCompatibleDC(NULL);
    void *pixels = NULL;
    HBITMAP image = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
    if (image) {
        HGDIOBJ previous = SelectObject(dc, image);
        cairo_surface_t *surface =
            cairo_image_surface_create_for_data(pixels, CAIRO_FORMAT_ARGB32, width, height, width * 4);
        cairo_t *cr = cairo_create(surface);
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        cairo_scale(cr, scale, scale);
        render(cr, (int)(height / scale));
        cairo_destroy(cr);
        cairo_surface_destroy(surface);
        SIZE size = {width, height};
        POINT origin = {0, 0};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(window, NULL, NULL, &size, dc, &origin, 0, &blend, ULW_ALPHA);
        SelectObject(dc, previous);
        DeleteObject(image);
    }
    DeleteDC(dc);
}

typedef struct {
    int remaining;
    HMONITOR monitor;
} Selection;

static BOOL CALLBACK select_monitor(HMONITOR monitor, HDC dc, LPRECT rect, LPARAM data) {
    (void)dc;
    (void)rect;
    Selection *selection = (Selection *)data;
    if (--selection->remaining) return TRUE;
    selection->monitor = monitor;
    return FALSE;
}

static void place(void) {
    Selection selection = {.remaining = placement.monitor};
    if (placement.monitor) EnumDisplayMonitors(NULL, NULL, select_monitor, (LPARAM)&selection);
    if (!selection.monitor) selection.monitor = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info = {.cbSize = sizeof info};
    if (!GetMonitorInfoW(selection.monitor, &info)) return;
    RECT area = info.rcWork;
    scale = GetDpiForWindow(window) / 96.;
    Placement p = fit_placement((int)((area.right - area.left) / scale), (int)((area.bottom - area.top) / scale));
    width = (int)(WIDTH * scale);
    height = MAX(1, area.bottom - area.top - (int)((p.top + p.bottom_margin) * scale));
    int x = p.right ? area.right - width - (int)(p.inset * scale) : area.left + (int)(p.inset * scale);
    SetWindowPos(window, HWND_BOTTOM, x, area.top + (int)(p.top * scale), width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static LRESULT CALLBACK handle(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case RESULT:
        complete((Request *)lp);
        return 0;
    case WM_TIMER:
        if (wp == CHECK) KillTimer(window, CHECK);
        check_visibility();
        if (showing && wp == REFRESH_TIMER) tick();
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK || wp == WTS_SESSION_UNLOCK) locked = wp == WTS_SESSION_LOCK;
        check_visibility();
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_POWERSETTINGCHANGE) {
            POWERBROADCAST_SETTING *state = (POWERBROADCAST_SETTING *)lp;
            if (state->DataLength == sizeof(DWORD)) asleep = state->Data[0] == 0;
        }
        check_visibility();
        if (showing) power_changed();
        return TRUE;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
    case WM_SETTINGCHANGE:
        if (window) {
            place();
            check_visibility();
            redraw();
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(w, &ps);
        if (showing) paint();
        EndPaint(w, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN: {
        TRACKMOUSEEVENT tracking = {sizeof tracking, TME_LEAVE, w, 0};
        TrackMouseEvent(&tracking);
        pointer(GET_X_LPARAM(lp) / scale, GET_Y_LPARAM(lp) / scale, msg == WM_LBUTTONDOWN);
        return 0;
    }
    case WM_MOUSELEAVE:
        pointer(-1, -1, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        scroll_by(-GET_WHEEL_DELTA_WPARAM(wp) * 48. / WHEEL_DELTA);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(w, msg, wp, lp);
    }
}

int main(void) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    desktop_init();
    WNDCLASSW cls = {.lpfnWndProc = handle,
                     .hInstance = GetModuleHandleW(NULL),
                     .hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)),
                     .lpszClassName = L"DesktopWidgets"};
    if (!RegisterClassW(&cls)) return 1;
    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls.lpszClassName, L"Desktop Widgets",
                             WS_POPUP, 0, 0, 1, 1, NULL, NULL, cls.hInstance, NULL);
    if (!window) return 1;
    place();
    WTSRegisterSessionNotification(window, NOTIFY_FOR_THIS_SESSION);
    RegisterPowerSettingNotification(window, &display_status, DEVICE_NOTIFY_WINDOW_HANDLE);
    const DWORD events[] = {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, EVENT_SYSTEM_MOVESIZEEND,
                            EVENT_OBJECT_SHOW,       EVENT_OBJECT_HIDE,        EVENT_OBJECT_LOCATIONCHANGE};
    for (size_t i = 0; i < G_N_ELEMENTS(events); i++)
        SetWinEventHook(events[i], events[i], NULL, changed, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    check_visibility();
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
