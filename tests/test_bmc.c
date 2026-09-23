#include "utils/bmc.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static unsigned int epoch = 1;
static int ready, writes, reads;
static bool offline, reset_on_write, reject_ready, fail_write;

int __wrap_open(const char *path, int flags, ...)
{
    (void)flags;
    if (offline) {
        errno = ENODATA;
        return -1;
    }
    if (strcmp(path, EPASS_BMC_SYSFS "/boot_epoch") == 0) return 10;
    if (strcmp(path, EPASS_BMC_SYSFS "/boot_ready") == 0) return 11;
    errno = ENOENT;
    return -1;
}

ssize_t __wrap_read(int fd, void *buf, size_t size)
{
    char text[32];
    reads++;
    int n = snprintf(text, sizeof(text), "%u\n", fd == 10 ? epoch : (unsigned int)ready);
    assert((size_t)n <= size);
    memcpy(buf, text, n);
    return n;
}

ssize_t __wrap_write(int fd, const void *buf, size_t size)
{
    assert(fd == 11 && size == 2 && memcmp(buf, "1\n", 2) == 0);
    writes++;
    if (fail_write) {
        errno = EIO;
        return -1;
    }
    if (reset_on_write) {
        epoch++;
        ready = 0;
        reset_on_write = false;
    } else if (!reject_ready) {
        ready = 1;
    }
    return size;
}

int __wrap_close(int fd)
{
    assert(fd == 10 || fd == 11);
    return 0;
}

int main(void)
{
    assert(bmc_boot_ready_poll(false) == 0);
    assert(writes == 0 && reads == 0);
    assert(bmc_boot_ready_poll(true) == 1 && writes == 1);
    assert(bmc_boot_ready_poll(true) == 0 && writes == 1);

    epoch++;
    ready = 0;
    assert(bmc_boot_ready_poll(true) == 1 && writes == 2);

    ready = 0;
    reset_on_write = true;
    assert(bmc_boot_ready_poll(true) == -1 && writes == 3);
    assert(bmc_boot_ready_poll(true) == 1 && writes == 4);

    ready = 0;
    reject_ready = true;
    assert(bmc_boot_ready_poll(true) == -1 && writes == 5);
    reject_ready = false;
    assert(bmc_boot_ready_poll(true) == 1 && writes == 6);

    offline = true;
    assert(bmc_boot_ready_poll(true) == -1 && writes == 6);
    offline = false;
    ready = 0;
    fail_write = true;
    assert(bmc_boot_ready_poll(true) == -1 && writes == 7);
    fail_write = false;
    assert(bmc_boot_ready_poll(true) == 1 && writes == 8);
    puts("BMC userspace handshake tests passed");
    return 0;
}
