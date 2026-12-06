// ---- iOS memory: start-up profile, memory-warning relief and footprint log (included by darwin.c)
//
// Written for the iOS port. It sets environment variables the runtime already reads (the renderer's staging trim,
// nvn/vulkan/exec.c, is one: it also hears the memory warnings through vk_memory_warning), listens to the system's
// memory warnings and logs what the process holds.
//   MHGU_IOS_MEM_PROFILE=off   keep the runtime's own defaults (for A/B measurements)
//   MHGU_IOS_MEM_LOG=<s>       seconds between [ios-mem] lines (default 30; 0: none)
//   Documents/ios_env.txt      NAME=value lines read at start-up (MHGU_* and MVK_CONFIG_* only; # starts a comment)
// A variable already in the environment (Xcode scheme, ios_env.txt) wins over the profile.

#include <TargetConditionals.h>

// Below this much RAM the profile applies: 4 GB and 6 GB devices. 8 GB devices report more.
#define IOS_PROFILE_BELOW_BYTES (7ull << 30)

static char g_ios_env_note[2048];  // what was set before log.txt was open (printed once it is)

static void ios_env_note(const char *name, const char *value, const char *from) {
    size_t n = strlen(g_ios_env_note);
    if (n + 1 < sizeof g_ios_env_note)
        snprintf(g_ios_env_note + n, sizeof g_ios_env_note - n, "[ios-mem] %s=%s (%s)\n", name, value, from);
}

static void ios_env_default(const char *name, const char *value) {
    if (getenv(name)) return;
    if (setenv(name, value, 0) == 0) ios_env_note(name, value, "profile");
}

static char *ios_env_trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) *--end = 0;
    return s;
}

static void ios_env_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    bool first = true;
    while (fgets(line, sizeof line, f)) {
        char *key = line;
        if (first && strncmp(key, "\xEF\xBB\xBF", 3) == 0) key += 3;  // (a text editor's byte order mark)
        first = false;
        key = ios_env_trim(key);
        char *eq = strchr(key, '=');
        if (*key == '#' || !eq) continue;
        *eq = 0;
        key = ios_env_trim(key);
        const char *value = ios_env_trim(eq + 1);
        if (strncmp(key, "MHGU_", 5) != 0 && strncmp(key, "MVK_CONFIG_", 11) != 0) continue;
        if (setenv(key, value, 1) == 0) ios_env_note(key, value, "ios_env.txt");
    }
    fclose(f);
}

static void ios_memory_profile(uint64_t ram_bytes) {
    const char *mode = getenv("MHGU_IOS_MEM_PROFILE");
    if (mode && strcmp(mode, "off") == 0) return;
    if (ram_bytes == 0 || ram_bytes >= IOS_PROFILE_BELOW_BYTES) return;
    // The renderer treats every non-Android build as a desktop and takes memory up front: a device memory reserve
    // (up to 1 GB), four 32 MB staging chunks and a spare one. The same renderer on Android phones takes none of it.
    ios_env_default("MHGU_VK_RESERVE_MB", "0");
    ios_env_default("MHGU_VK_STAGING", "0");
    ios_env_default("MHGU_VK_SPARE_CHUNK", "0");
    // The staging ring gives a chunk back after 8 s idle (2 s when memory runs short): exec.c, as on Android phones.
    ios_env_default("MHGU_VK_STAGING_TRIM", "1");
    // Only matters in IOS_WRITE_WATCH=1 builds (without write tracking there is no vertex cache); else 384 MB.
    ios_env_default("MHGU_VK_VC_MB", ram_bytes < (5ull << 30) ? "192" : "256");
    // MoltenVK keeps each shader's MSL source for a pipeline cache this port never writes out: keep it zlib'd.
    ios_env_default("MVK_CONFIG_SHADER_COMPRESSION_ALGORITHM", "2");
}

#if TARGET_OS_IPHONE

#include <mach/mach.h>
#include <malloc/malloc.h>
#include <os/proc.h>
#include <sys/sysctl.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <UIKit/UIKit.h>

// nvn/vulkan/exec.c (built with MHGU_IOS, as this file is): the staging ring gives idle memory back sooner.
#ifndef MHGU_NULL_BACKEND
extern void vk_memory_warning(void);
#else
static void vk_memory_warning(void) {}  // (NULL_GPU=1 builds have no renderer)
#endif

// Runs first of all, before Foundation or MoltenVK read the environment: plain C only.
static void ios_memory_apply_environment(void) {
    const char *home = getenv("CFFIXED_USER_HOME");
    if (!home || !*home) home = getenv("HOME");
    if (home && *home) {
        char path[1100];
        snprintf(path, sizeof path, "%s/Documents/ios_env.txt", home);
        ios_env_file(path);
    }
    uint64_t ram = 0;
    size_t len = sizeof ram;
    if (sysctlbyname("hw.memsize", &ram, &len, NULL, 0) != 0) ram = 0;
    ios_memory_profile(ram);
}

// Everything below runs on g_mem_queue (serial), so it needs no lock.
static dispatch_queue_t g_mem_queue;
static dispatch_source_t g_mem_pressure, g_mem_timer;
static id<MTLDevice> g_mem_metal;
static uint64_t g_mem_peak;

static uint64_t ios_footprint(void) {  // what Jetsam counts
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) != KERN_SUCCESS) return 0;
    return count >= TASK_VM_INFO_REV1_COUNT ? info.phys_footprint : 0;
}

static void ios_memory_line(const char *why) {
    const uint64_t used = ios_footprint(), left = os_proc_available_memory();
    if (used > g_mem_peak) g_mem_peak = used;
    fprintf(stderr,
            "[ios-mem] %s: footprint %llu MB (peak seen %llu), available %llu MB (limit about %llu MB), "
            "Metal %llu MB, guest mapped %llu MB\n",
            why, (unsigned long long)(used >> 20), (unsigned long long)(g_mem_peak >> 20),
            (unsigned long long)(left >> 20), (unsigned long long)((used + left) >> 20),
            (unsigned long long)(g_mem_metal ? (uint64_t)g_mem_metal.currentAllocatedSize >> 20 : 0),
            (unsigned long long)(atomic_load_explicit(&g_guest_mapped, memory_order_relaxed) >> 20));
}

static void ios_memory_device_line(void) {
    @autoreleasepool {
        g_mem_metal = MTLCreateSystemDefaultDevice();  // (+1, kept for the process's life)
        const char *bc = "unknown before iOS 16.4";
        if (@available(iOS 16.4, *))
            bc = g_mem_metal.supportsBCTextureCompression ? "yes" : "no (the game's textures are decoded on the CPU)";
        NSString *mvk = [NSProcessInfo processInfo].environment[@"MVK_CONFIG_SHADER_COMPRESSION_ALGORITHM"];
        fprintf(stderr, "[ios-mem] RAM %llu MB, GPU %s, BC textures: %s, MoltenVK sees shader compression %s\n",
                (unsigned long long)([NSProcessInfo processInfo].physicalMemory >> 20),
                g_mem_metal ? g_mem_metal.name.UTF8String : "none", bc, mvk ? mvk.UTF8String : "unset");
    }
}

// Safe from here whatever the game is doing: only the allocator's free pages go back. The renderer's own pools are
// not reachable from the platform layer.
static void ios_memory_relieve(const char *why) {
    static uint64_t last;
    const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if (last && now - last < NSEC_PER_SEC) return;
    last = now;
    ios_memory_line(why);
    const size_t freed = malloc_zone_pressure_relief(NULL, 0);
    fprintf(stderr, "[ios-mem] malloc gave %zu KB back to the system\n", freed >> 10);
}

// Once, after log.txt is open.
static void ios_memory_start(void) {
    static bool started;
    if (started) return;
    started = true;
    fputs(g_ios_env_note, stderr);

    g_mem_queue = dispatch_queue_create("mhgu.ios-memory",
        dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0));

    g_mem_pressure = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
        DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL, g_mem_queue);
    if (g_mem_pressure) {
        dispatch_source_set_event_handler(g_mem_pressure, ^{
            const bool critical = dispatch_source_get_data(g_mem_pressure) & DISPATCH_MEMORYPRESSURE_CRITICAL;
            vk_memory_warning();
            ios_memory_relieve(critical ? "memory pressure critical" : "memory pressure warning");
        });
        dispatch_resume(g_mem_pressure);
    }

    // didReceiveMemoryWarning, and the background: a smaller suspended app is killed later than a big one.
    NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
    [center addObserverForName:UIApplicationDidReceiveMemoryWarningNotification object:nil queue:nil
                    usingBlock:^(NSNotification *note) {
        (void)note;
        vk_memory_warning();
        dispatch_async(g_mem_queue, ^{ ios_memory_relieve("didReceiveMemoryWarning"); });
    }];
    [center addObserverForName:UIApplicationDidEnterBackgroundNotification object:nil queue:nil
                    usingBlock:^(NSNotification *note) {
        (void)note;
        dispatch_async(g_mem_queue, ^{ ios_memory_relieve("entered background"); });
    }];

    // The peak is sampled each second (shorter spikes can slip between samples: Instruments has the exact one).
    const char *e = getenv("MHGU_IOS_MEM_LOG");
    const int every = e ? atoi(e) : 30;
    g_mem_timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, g_mem_queue);
    if (g_mem_timer) {
        __block unsigned ticks = 0;
        dispatch_source_set_timer(g_mem_timer, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), NSEC_PER_SEC,
                                  NSEC_PER_SEC / 10);
        dispatch_source_set_event_handler(g_mem_timer, ^{
            if (ticks == 0) ios_memory_device_line();
            const uint64_t used = ios_footprint();
            if (used > g_mem_peak) g_mem_peak = used;
            if (every > 0 && ticks % (unsigned)every == 0) ios_memory_line("now");
            ticks++;
        });
        dispatch_resume(g_mem_timer);
    }
}

#else

static void ios_memory_apply_environment(void) {}
static void ios_memory_start(void) {}

#endif
