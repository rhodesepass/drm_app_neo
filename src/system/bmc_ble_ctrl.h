#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BMC_BLE_MAX_BONDS = 8,
    BMC_BLE_ALIAS_MAX = 32,
};

typedef struct {
    int slot;
    char bond_id[17];
    char name[25];
    uint32_t created_s;
    bool current;
} bmc_ble_bond_t;

typedef struct {
    char id[13];
    char alias[BMC_BLE_ALIAS_MAX + 1];
    char default_name[16];
} bmc_ble_name_info_t;

typedef struct {
    char id[13];
    char name[BMC_BLE_ALIAS_MAX + 1];
    char default_name[16];
    char ticket[32];
    int expires_in;
} bmc_ble_pair_open_t;

typedef enum {
    BMC_BLE_PAIR_IDLE = 0,
    BMC_BLE_PAIR_WAITING,
    BMC_BLE_PAIR_CONFIRM,
    BMC_BLE_PAIR_PAIRED,
} bmc_ble_pair_state_t;

typedef struct {
    bmc_ble_pair_state_t state;
    uint32_t session_id;
    char code[8];
    char client_name[32];
    char bond_id[17];
    int expires_in;
} bmc_ble_pair_status_t;

bool bmc_ble_get_name(bmc_ble_name_info_t *out);
bool bmc_ble_set_name(const char *alias);
int bmc_ble_list_bonds(bmc_ble_bond_t out[BMC_BLE_MAX_BONDS]);
bool bmc_ble_unpair(const char *bond_id_or_all);
bool bmc_ble_pair_open(bmc_ble_pair_open_t *out);
bool bmc_ble_pair_status(bmc_ble_pair_status_t *out);
bool bmc_ble_pair_confirm(uint32_t session_id, bool accept);
bool bmc_ble_pair_close(void);
void bmc_ble_factory_reset(void);

#ifdef __cplusplus
}
#endif
