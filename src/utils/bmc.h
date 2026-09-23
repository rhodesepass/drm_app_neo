#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifndef EPASS_BMC_SYSFS
#define EPASS_BMC_SYSFS "/sys/class/power_supply/epass-bmc"
#endif

int bmc_read_attribute(const char *name, char *value, size_t size);
int bmc_boot_ready_poll(bool application_ready);
