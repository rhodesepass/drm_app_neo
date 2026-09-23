#include "utils/bmc.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int bmc_read_attribute(const char *name, char *value, size_t size)
{
    char path[256];
    if (size < 2) return -1;
    value[0] = '\0';
    snprintf(path, sizeof(path), EPASS_BMC_SYSFS "/%s", name);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, value, size - 1);
    close(fd);
    if (n <= 0) return -1;
    value[n] = '\0';
    value[strcspn(value, "\r\n")] = '\0';
    return value[0] ? 0 : -1;
}

int bmc_boot_ready_poll(bool application_ready)
{
    char epoch[32], after[32], ready[16];
    if (!application_ready) return 0;
    if (bmc_read_attribute("boot_epoch", epoch, sizeof(epoch)) < 0 ||
        bmc_read_attribute("boot_ready", ready, sizeof(ready)) < 0)
        return -1;
    if (strcmp(ready, "1") == 0) return 0;

    int fd = open(EPASS_BMC_SYSFS "/boot_ready", O_WRONLY);
    if (fd < 0) return -1;
    ssize_t n = write(fd, "1\n", 2);
    int close_result = close(fd);
    if (n != 2 || close_result < 0) return -1;

    /* BMC may reset while the explicit userspace handshake is in flight. */
    if (bmc_read_attribute("boot_epoch", after, sizeof(after)) < 0 ||
        strcmp(epoch, after) != 0 ||
        bmc_read_attribute("boot_ready", ready, sizeof(ready)) < 0 ||
        strcmp(ready, "1") != 0)
        return -1;
    return 1;
}
