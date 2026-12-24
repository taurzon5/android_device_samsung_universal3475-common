/*
 * Copyright (C) 2017, The LineageOS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_NDEBUG 0
#define LOG_PARAMETERS

#define LOG_TAG "CameraWrapper"
#include <cutils/log.h>

#include <cutils/properties.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <set>

#include "CameraWrapper.h"
#include "Camera2Wrapper.h"

static int camera_device_open(const hw_module_t* module, const char* name,
                hw_device_t** device);
static int camera_get_number_of_cameras(void);
static int camera_get_camera_info(int camera_id, struct camera_info *info);
static int camera_set_callbacks(const camera_module_callbacks_t *callbacks);
static void camera_get_vendor_tag_ops(vendor_tag_ops_t* ops);
static int camera_open_legacy(const struct hw_module_t* module, const char* id, uint32_t halVersion, struct hw_device_t** device);
static int camera_set_torch_mode(const char* camera_id, bool enabled);

android::Mutex gCameraWrapperLock;

static camera_module_t *gVendorModule = 0;

static int check_vendor_module()
{
    int rv = 0;
    ALOGV("%s", __FUNCTION__);

    if(gVendorModule)
        return 0;

    rv = hw_get_module_by_class("camera", "vendor", (const hw_module_t **)&gVendorModule);
    if (rv)
        ALOGE("failed to open vendor camera module");
    return rv;
}

static struct hw_module_methods_t camera_module_methods = {
    .open = camera_device_open
};

camera_module_t HAL_MODULE_INFO_SYM = {
    .common = {
         .tag = HARDWARE_MODULE_TAG,
         .module_api_version = CAMERA_MODULE_API_VERSION_2_4,
         .hal_api_version = HARDWARE_HAL_API_VERSION,
         .id = CAMERA_HARDWARE_MODULE_ID,
         .name = "universal3475 Camera Wrapper",
         .author = "The LineageOS Project",
         .methods = &camera_module_methods,
         .dso = NULL,
         .reserved = {0},
    },
    .get_number_of_cameras = camera_get_number_of_cameras,
    .get_camera_info = camera_get_camera_info,
    .set_callbacks = camera_set_callbacks,
    .get_vendor_tag_ops = camera_get_vendor_tag_ops,
    .open_legacy = camera_open_legacy,
    .set_torch_mode = camera_set_torch_mode,
    .init = NULL,
    .reserved = {0},
};

static int camera_device_open(const hw_module_t* module, const char* name,
                hw_device_t** device)
{
    int rv = -EINVAL;

    if (name != NULL) {
        if (check_vendor_module())
            return -EINVAL;
        rv = camera2_device_open(module, name, device);
    }

    return rv;
}

/*
 * The stock HAL powers up a sensor and keeps /dev/video10x open while it builds its static
 * metadata. Both sensors share one FIMC-Lite interrupt, so the other sensor and the real camera
 * open then fail with EBUSY/EMFILE. Close the video nodes a vendor call leaves open.
 */
void snapshot_video_fds(std::set<int> *fds)
{
    DIR *d = opendir("/proc/self/fd");
    struct dirent *e;
    char path[64], target[128];

    if (!d)
        return;
    while ((e = readdir(d)) != NULL) {
        int fd = atoi(e->d_name);
        ssize_t n;

        if (fd <= 2 || fd == dirfd(d))
            continue;
        snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
        n = readlink(path, target, sizeof(target) - 1);
        if (n <= 0)
            continue;
        target[n] = 0;
        if (!strncmp(target, "/dev/video10", 12))
            fds->insert(fd);
    }
    closedir(d);
}

class VideoFdGuard {
public:
    explicit VideoFdGuard(const char *what) : mLock(gCameraWrapperLock), mWhat(what) {
        snapshot_video_fds(&mBefore);
    }
    ~VideoFdGuard() {
        std::set<int> after;

        snapshot_video_fds(&after);
        for (std::set<int>::iterator it = after.begin(); it != after.end(); ++it) {
            if (mBefore.count(*it) == 0) {
                ALOGI("closing video node fd %d left open by %s", *it, mWhat);
                close(*it);
            }
        }
    }
private:
    android::Mutex::Autolock mLock; /* or this could close the nodes of a camera being opened */
    const char *mWhat;
    std::set<int> mBefore;
};

static int camera_get_number_of_cameras(void)
{
    ALOGV("%s", __FUNCTION__);
    if (check_vendor_module())
        return 0;
    VideoFdGuard guard("get_number_of_cameras");
    return gVendorModule->get_number_of_cameras();
}

static int camera_get_camera_info(int camera_id, struct camera_info *info)
{
    int rv;

    ALOGV("%s", __FUNCTION__);
    if (check_vendor_module())
        return 0;
    VideoFdGuard guard("get_camera_info");
    rv = gVendorModule->get_camera_info(camera_id, info);
    if (rv == 0 && info) {
        char val[PROPERTY_VALUE_MAX];
        char key[64];

        /* for devices whose sensors are not mounted as the stock HAL reports */
        snprintf(key, sizeof(key), "ro.vendor.camera.orientation.%d", camera_id);
        if (property_get(key, val, "") > 0)
            info->orientation = atoi(val);
    }
    return rv;
}

static int camera_set_callbacks(const camera_module_callbacks_t *callbacks)
{
    ALOGV("%s", __FUNCTION__);
    if (check_vendor_module())
        return 0;
    VideoFdGuard guard("set_callbacks");
    return gVendorModule->set_callbacks(callbacks);
}

static void camera_get_vendor_tag_ops(vendor_tag_ops_t* ops)
{
    ALOGV("%s", __FUNCTION__);
    if (check_vendor_module())
        return;
    VideoFdGuard guard("get_vendor_tag_ops");
    return gVendorModule->get_vendor_tag_ops(ops);
}

static int camera_open_legacy(const struct hw_module_t* module, const char* id, uint32_t halVersion, struct hw_device_t** device)
{
    (void)halVersion;
    ALOGV("%s", __FUNCTION__);
    if (check_vendor_module())
        return 0;
    return camera2_device_open(module, id, device);
}

static int camera_set_torch_mode(const char* camera_id, bool enabled)
{
    ALOGV("%s", __FUNCTION__);
    if (check_vendor_module())
        return 0;
    return gVendorModule->set_torch_mode(camera_id, enabled);
}
