#define _POSIX_C_SOURCE 200809L

#include "system/boot_source.h"
#include "system/factory_reset.h"
#include "system/sd_format.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_boot_source(void)
{
    assert(boot_source_from_cmdline("quiet root=ubi0:rootfs rw") == BOOT_SOURCE_NAND);
    assert(boot_source_from_cmdline("root=/dev/mmcblk0p2 rootwait") == BOOT_SOURCE_UNKNOWN);
    assert(boot_source_from_cmdline("root=ubi0:rootfs_data") == BOOT_SOURCE_UNKNOWN);
    assert(boot_source_from_cmdline("") == BOOT_SOURCE_UNKNOWN);
    assert(boot_source_from_cmdline(NULL) == BOOT_SOURCE_UNKNOWN);
    assert(boot_source_path_is_on_sd("/sd/app/maintenance"));
    assert(boot_source_path_is_on_sd("/sd"));
    assert(!boot_source_path_is_on_sd("/sdcard/app"));
}

static void test_format_helpers(void)
{
    const char *mountinfo =
        "30 22 179:1 / /sd rw - vfat /dev/mmcblk0p1 rw\n"
        "31 30 179:1 /assets /sd/assets\\040copy rw - vfat "
        "/dev/mmcblk0p1 rw\n"
        "32 22 179:0 / /media/raw rw - ext4 /dev/mmcblk0 rw\n"
        "33 22 179:2 / / rw - ext4 /dev/mmcblk0p2 rw\n"
        "34 22 179:4 / /sd rw - vfat /dev/mmcblk0p4 rw\n"
        "40 22 8:1 / /media/other rw - ext4 /dev/sda1 rw\n";
    sd_format_mounts_t mounts;
    sd_format_t format;
    char tool[64];
    char function[32];
    const char *script = sd_format_fdisk_script();

    assert(sd_format_mountinfo_collect(mountinfo, SD_FORMAT_MODE_FULL_CARD, &mounts) == 0);
    assert(mounts.count == 5U);
    assert(strcmp(mounts.paths[0], "/sd") == 0);
    assert(strcmp(mounts.paths[1], "/sd/assets copy") == 0);
    assert(strcmp(mounts.paths[2], "/media/raw") == 0);
    assert(strcmp(mounts.paths[3], "/") == 0);
    assert(strcmp(mounts.paths[4], "/sd") == 0);

    assert(sd_format_mountinfo_collect(mountinfo, SD_FORMAT_MODE_DATA_PARTITION, &mounts) == 0);
    assert(mounts.count == 1U);
    assert(strcmp(mounts.paths[0], "/sd") == 0);
    assert(sd_format_mountinfo_collect(mountinfo, SD_FORMAT_MODE_UNKNOWN, &mounts) != 0);

    assert(sd_format_device_source_is_target_partition("/dev/mmcblk0p1"));
    assert(sd_format_device_source_is_target_partition("/dev/mmcblk0p12"));
    assert(!sd_format_device_source_is_target_partition("/dev/mmcblk1p1"));
    assert(!sd_format_device_source_is_target_partition("/dev/mmcblk0"));

    assert(strstr(script, "o\n") == script);
    assert(strstr(script, "n\np\n1\n2048\n\n") != NULL);
    assert(strstr(script, "t\nc\n") != NULL);
    assert(strstr(script, "\nw\n") != NULL);
    assert(strstr(script, "\n2\n") == NULL);

    assert(sd_format_find_tool("sh", "/bin:/usr/bin", tool, sizeof(tool)) == 0);
    assert(tool[0] == '/');

    assert(sd_format_parse_usb_func("OK state=ACTIVE func=mtp suspended=0",
                                    function, sizeof(function)) == 0);
    assert(strcmp(function, "mtp") == 0);
    assert(sd_format_parse_usb_func("OK func=epass", function, sizeof(function)) == 0);
    assert(strcmp(function, "epass") == 0);
    assert(sd_format_parse_usb_func("ERR usage: status", function, sizeof(function)) != 0);
    assert(sd_format_parse_usb_func("OK state=ACTIVE suspended=0", function, sizeof(function)) != 0);
    assert(sd_format_parse_usb_func("OK func=mtp", function, 3U) != 0);

    sd_format_init(&format);
    assert(!sd_format_capable(&format));
    assert(sd_format_mode(&format) == SD_FORMAT_MODE_UNKNOWN);
    assert(strstr(sd_format_capability_reason(&format), "尚未") != NULL);
    assert(sd_format_cancel(&format));
    assert(sd_format_phase(&format) == SD_FORMAT_CANCELLED);
    sd_format_init(&format);
    format.destructive = true;
    assert(!sd_format_cancel(&format));
}

static void test_factory_reset(void)
{
    const char *overlay_root =
        "21 1 0:19 / /rom rw,noatime - ubifs ubi0:rootfs rw\n"
        "22 21 0:20 / / rw,noatime - overlay overlayfs:root "
        "rw,lowerdir=/,upperdir=/overlay/upper,workdir=/overlay/work\n"
        "23 22 0:6 / /dev rw - devtmpfs devtmpfs rw\n";
    char path[] = "/tmp/epass_factory_reset_XXXXXX";
    char error[256];
    factory_reset_t state;
    int fd;

    assert(factory_reset_root_is_overlay(overlay_root));
    assert(!factory_reset_root_is_overlay(
        "21 1 0:19 / / rw,noatime - ubifs ubi0:rootfs rw\n"));
    assert(!factory_reset_root_is_overlay(
        "21 1 0:19 / / rw - ext4 /dev/mmcblk0p2 rw\n"
        "22 21 0:20 / /mnt/x rw - overlay overlayfs:x rw,lowerdir=/a\n"));
    assert(factory_reset_root_is_overlay(
        "22 21 0:20 / / rw shared:1 master:2 - overlay overlayfs:root rw\n"));
    assert(!factory_reset_root_is_overlay("22 21 0:20 / / rw\n"));
    assert(!factory_reset_root_is_overlay(""));
    assert(!factory_reset_root_is_overlay(NULL));

    fd = mkstemp(path);
    assert(fd >= 0);
    close(fd);
    assert(unlink(path) == 0);
    assert(factory_reset_write_marker(path, error, sizeof(error)) == 0);
    assert(access(path, F_OK) == 0);
    assert(factory_reset_write_marker(path, error, sizeof(error)) == 0);
    assert(unlink(path) == 0);
    assert(factory_reset_write_marker("/nonexistent_dir/marker", error, sizeof(error)) != 0);
    assert(error[0] != '\0');

    memset(&state, 0, sizeof(state));
    snprintf(state.reason, sizeof(state.reason), "测试原因");
    assert(factory_reset_arm(&state, error, sizeof(error)) != 0);
    assert(strcmp(error, "测试原因") == 0);
}

int main(void)
{
    test_boot_source();
    test_format_helpers();
    test_factory_reset();
    return 0;
}
