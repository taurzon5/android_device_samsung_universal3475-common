LOCAL_PATH := $(call my-dir)

# libsec-ril only accepts OEM (Multiclient) connections from processes whose
# /proc/<pid>/cmdline is on a built-in whitelist, which has /system/bin/gpsd
# but not /vendor/bin/gpsd.  Rejected, gpsd retries every 20 s and leaks a
# pipe pair each time until FD_SET aborts it at fd 1024 (~2 h 48 min).
# Start gpsd through this symlink so its argv[0] matches; the linker still
# sees /vendor/bin/gpsd as the real path, so the gpsd shim keeps matching.
include $(CLEAR_VARS)
LOCAL_MODULE := gpsd_system_symlink
LOCAL_MODULE_TAGS := optional
LOCAL_POST_INSTALL_CMD := mkdir -p $(TARGET_OUT)/bin && ln -sf /vendor/bin/gpsd $(TARGET_OUT)/bin/gpsd
include $(BUILD_PHONY_PACKAGE)
