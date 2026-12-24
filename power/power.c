/*
 * Minimal power HAL for universal3475: touch and launch boost through the CPU
 * interactive governor's boostpulse, and a touch boost of the Mali GPU's DVFS
 * floor. Governor tunables are set in init.power.rc.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LOG_TAG "universal3475 PowerHAL"
#include <utils/Log.h>

#include <hardware/hardware.h>
#include <hardware/power.h>

#define BOOSTPULSE_PATH "/sys/devices/system/cpu/cpufreq/interactive/boostpulse"

/*
 * GPU touch boost. The Mali governor (Interactive, 100 ms period, 350 MHz floor from
 * init.power.rc) sees the short bursts of a touch animation as moderate load, because the GPU
 * powers down between frames: pulling down the notification shade ran at 350-533 MHz at 100%
 * utilization and more than half of its frames missed their deadline. Hold the top level from
 * the first touch until shortly after the last one (the fling and settle animation), as the CPU
 * boostpulse does. With a 933 MHz top level (overclocked kernel) the janky frames of a shade pull
 * went from 53% to 34-40%.
 */
#define GPU_MIN_LOCK_PATH "/sys/devices/11400000.mali/dvfs_min_lock"
#define GPU_TABLE_PATH "/sys/devices/11400000.mali/dvfs_table"
#define GPU_BOOST_HOLD_MS 500
/* the floor init.power.rc sets, restored if a previous instance of this HAL died while boosting */
#define GPU_FLOOR_DEFAULT_MHZ 350

static pthread_mutex_t gpu_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gpu_cond;
static struct timespec gpu_release_at;
static bool gpu_boost_ready;
static bool gpu_boosted;
static int gpu_top_mhz; /* the highest level of this kernel */
static int gpu_floor_mhz; /* the floor in force before the boost; <= 0: none */

static void sysfs_write(const char *path, const char *s)
{
    size_t len = strlen(s);
    int fd = open(path, O_WRONLY | O_CLOEXEC);

    if (fd < 0) {
        ALOGE("Error opening %s: %s", path, strerror(errno));
        return;
    }
    if (write(fd, s, len) != (ssize_t)len)
        ALOGE("Error writing %s to %s: %s", s, path, strerror(errno));
    close(fd);
}

static void boostpulse(void)
{
    sysfs_write(BOOSTPULSE_PATH, "1");
}

static bool gpu_read_floor(int *mhz)
{
    char buf[16];
    ssize_t n;
    int fd = open(GPU_MIN_LOCK_PATH, O_RDONLY | O_CLOEXEC);

    if (fd < 0)
        return false;
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return false;
    buf[n] = '\0';
    *mhz = atoi(buf);
    return true;
}

/* the table lists the levels in MHz, separated by spaces */
static int gpu_read_top(void)
{
    char buf[256], *p = buf, *end;
    long mhz, top = 0;
    ssize_t n;
    int fd = open(GPU_TABLE_PATH, O_RDONLY | O_CLOEXEC);

    if (fd < 0)
        return 0;
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return 0;
    buf[n] = '\0';
    while ((mhz = strtol(p, &end, 10)), end != p) {
        if (mhz > top)
            top = mhz;
        p = end;
    }
    return top;
}

static void gpu_write_floor(int mhz)
{
    char buf[16];

    /* 0 releases the lock */
    snprintf(buf, sizeof(buf), "%d", mhz > 0 ? mhz : 0);
    sysfs_write(GPU_MIN_LOCK_PATH, buf);
}

static bool timespec_reached(const struct timespec *now, const struct timespec *t)
{
    return now->tv_sec > t->tv_sec || (now->tv_sec == t->tv_sec && now->tv_nsec >= t->tv_nsec);
}

static void *gpu_release_thread(void *arg __unused)
{
    pthread_mutex_lock(&gpu_lock);
    for (;;) {
        struct timespec now;

        while (!gpu_boosted)
            pthread_cond_wait(&gpu_cond, &gpu_lock);
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (timespec_reached(&now, &gpu_release_at)) {
            gpu_write_floor(gpu_floor_mhz);
            gpu_boosted = false;
            continue;
        }
        /* each new hint moves gpu_release_at later; wake up then and check again */
        pthread_cond_timedwait(&gpu_cond, &gpu_lock, &gpu_release_at);
    }
    return NULL;
}

static void gpu_boost(void)
{
    if (!gpu_boost_ready)
        return;

    pthread_mutex_lock(&gpu_lock);
    clock_gettime(CLOCK_MONOTONIC, &gpu_release_at);
    gpu_release_at.tv_nsec += GPU_BOOST_HOLD_MS * 1000000L;
    while (gpu_release_at.tv_nsec >= 1000000000L) {
        gpu_release_at.tv_nsec -= 1000000000L;
        gpu_release_at.tv_sec++;
    }
    if (!gpu_boosted) {
        int floor;

        if (gpu_read_floor(&floor) && floor < gpu_top_mhz) {
            gpu_floor_mhz = floor;
            gpu_write_floor(gpu_top_mhz);
            gpu_boosted = true;
            pthread_cond_signal(&gpu_cond);
        }
    }
    pthread_mutex_unlock(&gpu_lock);
}

static void power_init(struct power_module *module __unused)
{
    pthread_condattr_t attr;
    pthread_t thread;
    int floor;

    gpu_top_mhz = gpu_read_top();
    if (gpu_top_mhz <= GPU_FLOOR_DEFAULT_MHZ) {
        ALOGE("GPU touch boost disabled: no usable %s", GPU_TABLE_PATH);
        return;
    }
    if (gpu_read_floor(&floor) && floor == gpu_top_mhz)
        gpu_write_floor(GPU_FLOOR_DEFAULT_MHZ);

    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&gpu_cond, &attr);
    pthread_condattr_destroy(&attr);
    if (pthread_create(&thread, NULL, gpu_release_thread, NULL) == 0) {
        pthread_detach(thread);
        gpu_boost_ready = true;
    } else {
        ALOGE("GPU touch boost disabled: cannot start its thread");
    }
}

static void power_set_interactive(struct power_module *module __unused, int on __unused)
{
}

static void power_hint(struct power_module *module __unused, power_hint_t hint,
                       void *data __unused)
{
    switch (hint) {
    case POWER_HINT_INTERACTION:
        boostpulse();
        gpu_boost();
        break;
    case POWER_HINT_LAUNCH:
        boostpulse();
        break;
    default:
        break;
    }
}

static struct hw_module_methods_t power_module_methods = {
    .open = NULL,
};

struct power_module HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = POWER_MODULE_API_VERSION_0_2,
        .hal_api_version = HARDWARE_HAL_API_VERSION,
        .id = POWER_HARDWARE_MODULE_ID,
        .name = "universal3475 Power HAL",
        .author = "gteslte",
        .methods = &power_module_methods,
    },
    .init = power_init,
    .setInteractive = power_set_interactive,
    .powerHint = power_hint,
};
