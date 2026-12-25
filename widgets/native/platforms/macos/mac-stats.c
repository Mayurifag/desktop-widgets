#include "desktop.h"
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/ps/IOPSKeys.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <sys/mount.h>
#include <sys/sysctl.h>

static int number(CFDictionaryRef dict, CFStringRef key) {
    CFNumberRef n = CFDictionaryGetValue(dict, key);
    int value;
    return n && CFGetTypeID(n) == CFNumberGetTypeID() && CFNumberGetValue(n, kCFNumberIntType, &value) ? value : -1;
}

static gboolean matches(CFDictionaryRef dict, CFStringRef key, CFTypeRef expected) {
    CFTypeRef value = CFDictionaryGetValue(dict, key);
    return value && CFEqual(value, expected);
}

Power power_status(void) {
    Power p = {.minutes = -1, .percent = -1};
    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    if (!info) return p;
    CFArrayRef list = IOPSCopyPowerSourcesList(info);
    if (list) {
        p.known = p.ac = TRUE;
        for (CFIndex i = 0; i < CFArrayGetCount(list); i++) {
            CFDictionaryRef d = IOPSGetPowerSourceDescription(info, CFArrayGetValueAtIndex(list, i));
            if (!d || !matches(d, CFSTR(kIOPSTypeKey), CFSTR(kIOPSInternalBatteryType))) continue;
            p.ac = matches(d, CFSTR(kIOPSPowerSourceStateKey), CFSTR(kIOPSACPowerValue));
            p.percent = number(d, CFSTR(kIOPSCurrentCapacityKey));
            p.minutes = number(d, CFSTR(kIOPSTimeToEmptyKey));
            break;
        }
        CFRelease(list);
    }
    CFRelease(info);
    return p;
}

static char *identify(char *path, guint64 *memory) {
    const char *prefixes[] = {"/System/Volumes/Preboot/Cryptexes/App/", "/System/Cryptexes/App/"};
    for (size_t i = 0; i < G_N_ELEMENTS(prefixes); i++)
        if (g_str_has_prefix(path, prefixes[i])) path += strlen(prefixes[i]) - 1;
    const char *system[] = {"/usr/bin/", "/usr/sbin/", "/bin/", "/sbin/", "/usr/libexec/", "/Library/Apple/System/"};
    for (size_t i = 0; i < G_N_ELEMENTS(system); i++)
        if (g_str_has_prefix(path, system[i])) *memory = 0;
    if (g_str_has_prefix(path, "/System/") && !g_str_has_prefix(path, "/System/Applications/")) *memory = 0;
    char *end = strstr(path, ".app/Contents/");
    char *bundle = strstr(path, ".AppBundle/");
    if (bundle && (!end || bundle < end)) {
        char *contents = strstr(bundle, "/Contents/");
        if (contents) end = contents;
    }
    if (end) *end = 0;
    char *name = strrchr(path, '/');
    return g_strdup(name ? name + 1 : path);
}

gboolean snapshot(Snapshot *s) {
    int count = proc_listallpids(NULL, 0);
    if (count < 1 || count > INT_MAX / (int)sizeof(pid_t) - 128) return FALSE;
    int bytes = (count + 128) * (int)sizeof(pid_t);
    g_autofree pid_t *pids = g_malloc((gsize)bytes);
    count = proc_listallpids(pids, bytes);
    if (count < 1 || count > bytes / (int)sizeof(pid_t)) return FALSE;
    mach_timebase_info_data_t base;
    mach_timebase_info(&base);
    s->seconds_per_tick = 1e-9 * base.numer / base.denom;
    for (int i = 0; i < count; i++) {
        pid_t pid = pids[i];
        struct rusage_info_v2 usage;
        if (pid <= 0 || proc_pid_rusage(pid, RUSAGE_INFO_V2, (rusage_info_t *)&usage)) continue;
        char path[PROC_PIDPATHINFO_MAXSIZE];
        if (proc_pidpath(pid, path, sizeof path) <= 0 && proc_name(pid, path, sizeof path) <= 0) continue;
        Process p = {.pid = (guint)pid,
                     .birth = usage.ri_proc_start_abstime,
                     .memory = usage.ri_phys_footprint,
                     .ticks = usage.ri_user_time + usage.ri_system_time};
        p.name = identify(path, &p.memory);
        g_array_append_val(s->list, p);
    }
    mach_port_t host = mach_host_self();
    host_cpu_load_info_data_t cpu;
    mach_msg_type_number_t n = HOST_CPU_LOAD_INFO_COUNT;
    if (host_statistics(host, HOST_CPU_LOAD_INFO, (host_info_t)&cpu, &n) == KERN_SUCCESS) {
        for (int i = 0; i < CPU_STATE_MAX; i++)
            s->total += cpu.cpu_ticks[i];
        s->idle = cpu.cpu_ticks[CPU_STATE_IDLE];
    }
    vm_statistics64_data_t vm;
    n = HOST_VM_INFO64_COUNT;
    if (host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm, &n) == KERN_SUCCESS) {
        gint64 pages = (gint64)vm.active_count + vm.inactive_count + vm.wire_count + vm.speculative_count +
                       vm.compressor_page_count - vm.purgeable_count - vm.external_page_count;
        s->used = (guint64)MAX(pages, 0) * vm_kernel_page_size;
        size_t size = sizeof s->ram;
        sysctlbyname("hw.memsize", &s->ram, &size, NULL, 0);
    }
    mach_port_deallocate(mach_task_self(), host);
    return TRUE;
}

static void accessory(GPtrArray *rows, CFDictionaryRef d) {
    CFStringRef transport = CFDictionaryGetValue(d, CFSTR("Transport Type"));
    if (!transport || !CFStringHasPrefix(transport, CFSTR("Bluetooth")) ||
        matches(d, CFSTR("Is Present"), kCFBooleanFalse))
        return;
    char name[256] = "Bluetooth device";
    CFStringRef label = CFDictionaryGetValue(d, CFSTR("Name"));
    if (label) CFStringGetCString(label, name, sizeof name, kCFStringEncodingUTF8);
    else if (matches(d, CFSTR("Part Identifier"), CFSTR("Case"))) g_strlcpy(name, "Earbud case", sizeof name);
    g_autoptr(GString) value = g_string_new(NULL);
    CFArrayRef parts = CFDictionaryGetValue(d, CFSTR("Combined Parts"));
    gboolean charged = TRUE;
    for (CFIndex i = 0; parts && i < CFArrayGetCount(parts); i++) {
        CFDictionaryRef part = CFArrayGetValueAtIndex(parts, i);
        int level = number(part, CFSTR("Current Capacity"));
        if (level < 0 || level > 100 || matches(part, CFSTR("Is Present"), kCFBooleanFalse)) continue;
        const char *side = matches(part, CFSTR("Part Identifier"), CFSTR("Left"))    ? "L"
                           : matches(part, CFSTR("Part Identifier"), CFSTR("Right")) ? "R"
                                                                                     : NULL;
        if (!side) continue;
        g_string_append_printf(value, "%s%s %d%%", value->len ? " · " : "", side, level);
        if (level < 100) charged = FALSE;
    }
    if (!value->len) {
        int level = number(d, CFSTR("Current Capacity"));
        if (level < 0 || level >= 100) return;
        g_string_printf(value, "%d%%", level);
    } else if (charged) return;
    row(rows, name, value->str);
}

static void accessories(GPtrArray *rows) {
    g_autofree char *xml = command(NULL, (const char *[]){"/usr/bin/pmset", "-g", "accps", "-xml", NULL});
    guint start = rows->len;
    row(rows, "Bluetooth batteries", NULL);
    if (!xml) row(rows, "Bluetooth", "Unavailable");
    const char *p = xml;
    while (p && (p = strstr(p, "<?xml"))) {
        const char *end = strstr(p, "</plist>");
        if (!end) break;
        end += 8;
        CFDataRef bytes = CFDataCreate(NULL, (const UInt8 *)p, end - p);
        CFPropertyListRef d = CFPropertyListCreateWithData(NULL, bytes, 0, NULL, NULL);
        if (d && CFGetTypeID(d) == CFDictionaryGetTypeID()) accessory(rows, d);
        if (d) CFRelease(d);
        CFRelease(bytes);
        p = end;
    }
    if (rows->len == start + 1) g_ptr_array_remove_index(rows, start);
}

typedef struct {
    uint32_t key;
    uint8_t version_and_limits[24];
    uint32_t size, type;
    uint8_t attributes[4], result, status, command, padding;
    uint32_t index, value;
    uint8_t rest[28];
} SMC;

_Static_assert(sizeof(SMC) == 80 && offsetof(SMC, value) == 48, "Unexpected SMC ABI");
enum { READ_VALUE = 5, READ_INDEX = 8, READ_INFO = 9 };

static gboolean query(io_connect_t connection, SMC input, SMC *output) {
    size_t size = sizeof *output;
    return IOConnectCallStructMethod(connection, 2, &input, sizeof input, output, &size) == KERN_SUCCESS &&
           size == sizeof *output && !output->result;
}

static uint32_t key_code(const char *text) {
    uint32_t key;
    memcpy(&key, text, sizeof key);
    return GUINT32_FROM_BE(key);
}

static gboolean describe(io_connect_t connection, uint32_t key, SMC *input) {
    SMC info;
    if (!query(connection, (SMC){.key = key, .command = READ_INFO}, &info) || info.size != 4) return FALSE;
    *input = (SMC){.command = READ_VALUE, .key = key, .size = 4, .type = info.type};
    return TRUE;
}

static void temperatures(Request *request, io_connect_t connection) {
    static GArray *keys;
    if (!keys) {
        SMC read, reply;
        if (!describe(connection, key_code("#KEY"), &read) || !query(connection, read, &reply)) return;
        uint32_t count = GUINT32_FROM_BE(reply.value);
        if (count > 65536) return;
        g_autoptr(GArray) discovered = g_array_new(FALSE, FALSE, sizeof(SMC));
        for (uint32_t i = 0; i < count; i++) {
            if (!current(request)) return;
            if (!query(connection, (SMC){.command = READ_INDEX, .index = i}, &reply)) continue;
            uint32_t key = GUINT32_TO_BE(reply.key);
            const char *name = (const char *)&key;
            gboolean fan = name[0] == 'F' && name[2] == 'A' && name[3] == 'c';
            gboolean cpu = name[0] == 'T' && (name[1] == 'p' || name[1] == 'e' || (name[1] == 's' && name[3] != 'P'));
            if ((fan || cpu) && describe(connection, reply.key, &read) && read.type == key_code("flt "))
                g_array_append_val(discovered, read);
        }
        if (!discovered->len) return;
        keys = g_steal_pointer(&discovered);
    }
    double heat = 0;
    int readings = 0;
    g_autoptr(GArray) fans = g_array_new(FALSE, FALSE, sizeof(unsigned));
    for (guint i = 0; i < keys->len; i++) {
        SMC read = g_array_index(keys, SMC, i), reply;
        if (!query(connection, read, &reply)) continue;
        float value;
        memcpy(&value, &reply.value, sizeof value);
        if (read.key >> 24 == 'F') {
            if (!(value >= 0 && value <= 100000)) continue;
            unsigned rpm = (unsigned)(value + 0.5f);
            g_array_append_val(fans, rpm);
        } else if (value > 10 && value <= 150) {
            heat += value;
            readings++;
        }
    }
    thermal_row(request->rows, readings ? heat / readings : -1, fans);
}

void sensors(Request *request) {
    GPtrArray *rows = request->rows;
    row(rows, "System", NULL);
    io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSMCKeysEndpoint"));
    if (service) {
        io_connect_t connection;
        if (IOServiceOpen(service, mach_task_self(), 0, &connection) == KERN_SUCCESS) {
            temperatures(request, connection);
            IOServiceClose(connection);
        }
        IOObjectRelease(service);
    }
    if (rows->len == 1) row(rows, "CPU", "Unavailable");
    if (!current(request)) return;
    accessories(rows);
    struct statfs fs = {0};
    statfs(g_get_home_dir(), &fs);
    guint64 available = fs.f_bavail * fs.f_bsize;
    row(rows, fs.f_blocks && available < 26843545600ULL ? "Low disk space" : "Disk space", NULL);
    disk(rows, "Mac", available, fs.f_blocks * fs.f_bsize);
    const char *sd = g_getenv("SD_MOUNT");
    if (sd && *sd) {
        if (statfs(sd, &fs) || strcmp(fs.f_mntonname, sd)) disk(rows, "SD card", 0, 0);
        else disk(rows, "SD card", fs.f_bavail * fs.f_bsize, fs.f_blocks * fs.f_bsize);
    }
}
