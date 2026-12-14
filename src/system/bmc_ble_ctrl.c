#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "system/bmc_ble_ctrl.h"
#include "system/streetpass.h"
#include "utils/cJSON.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef EPASS_PC_TARGET
#include <sys/file.h>

#define BMC_BLE_SYSFS "/sys/class/power_supply/epass-bmc/ble_request"
#define BMC_BLE_LOCK  "/run/epble.lock"

static bool ble_exchange(const char *command, char *reply, size_t cap)
{
    if (!command || !*command || !reply || cap < 2) return false;
    reply[0] = '\0';

    int lock = open(BMC_BLE_LOCK, O_CREAT | O_CLOEXEC | O_RDWR, 0600);
    if (lock < 0) return false;
    while (flock(lock, LOCK_EX) < 0) {
        if (errno != EINTR) { close(lock); return false; }
    }

    bool ok = false;
    int wfd = open(BMC_BLE_SYSFS, O_WRONLY | O_CLOEXEC);
    if (wfd >= 0) {
        size_t len = strlen(command);
        const char *p = command;
        bool wrote = true;
        while (len) {
            ssize_t n = write(wfd, p, len);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) { wrote = false; break; }
            p += n;
            len -= (size_t)n;
        }
        close(wfd);
        if (wrote) {
            int rfd = open(BMC_BLE_SYSFS, O_RDONLY | O_CLOEXEC);
            if (rfd >= 0) {
                size_t got = 0;
                while (got + 1 < cap) {
                    ssize_t n = read(rfd, reply + got, cap - 1 - got);
                    if (n < 0 && errno == EINTR) continue;
                    if (n <= 0) break;
                    got += (size_t)n;
                }
                close(rfd);
                reply[got] = '\0';
                while (got > 0 && (reply[got - 1] == '\n' || reply[got - 1] == '\r'))
                    reply[--got] = '\0';
                ok = got > 0;
            }
        }
    }

    flock(lock, LOCK_UN);
    close(lock);
    return ok;
}
#else
static struct {
    bool initialized;
    char alias[BMC_BLE_ALIAS_MAX + 1];
    bmc_ble_bond_t bonds[BMC_BLE_MAX_BONDS];
    int bond_count;
    bool pair_open;
    bool nc_pending;
    bool paired_just_now;
    uint32_t session_id;
} pc_mock;

static void pc_mock_init(void)
{
    if (pc_mock.initialized) return;
    pc_mock.initialized = true;
    snprintf(pc_mock.alias, sizeof(pc_mock.alias), "ePass-Mock");
    pc_mock.bond_count = 1;
    pc_mock.bonds[0].slot = 0;
    snprintf(pc_mock.bonds[0].bond_id, sizeof(pc_mock.bonds[0].bond_id), "0102030405060708");
    snprintf(pc_mock.bonds[0].name, sizeof(pc_mock.bonds[0].name), "epntool@pc");
    pc_mock.bonds[0].created_s = 1765300000u;
    pc_mock.bonds[0].current = false;
    pc_mock.session_id = 1;
}

static bool ble_exchange(const char *command, char *reply, size_t cap)
{
    pc_mock_init();
    if (!strcmp(command, "ble-name")) {
        snprintf(reply, cap, "{\"id\":\"020000001234\",\"name\":\"%s\",\"default_name\":\"EPASS-1234\"}",
                 pc_mock.alias);
        return true;
    }
    if (!strcmp(command, "ble-name-set") || !strncmp(command, "ble-name-set ", 13)) {
        const char *val = command[12] == ' ' ? command + 13 : "";
        snprintf(pc_mock.alias, sizeof(pc_mock.alias), "%s", val);
        snprintf(reply, cap, "{\"name\":\"%s\",\"default_name\":\"EPASS-1234\"}", pc_mock.alias);
        return true;
    }
    if (!strcmp(command, "ble-bonds")) {
        size_t pos = (size_t)snprintf(reply, cap, "{\"bonds\":[");
        for (int i = 0; i < pc_mock.bond_count && pos + 80 < cap; ++i) {
            pos += (size_t)snprintf(reply + pos, cap - pos,
                                    "%s{\"slot\":%d,\"bond_id\":\"%s\",\"client_name\":\"%s\",\"created_s\":%u,\"active\":%s}",
                                    i ? "," : "", pc_mock.bonds[i].slot, pc_mock.bonds[i].bond_id,
                                    pc_mock.bonds[i].name, pc_mock.bonds[i].created_s,
                                    pc_mock.bonds[i].current ? "true" : "false");
        }
        snprintf(reply + pos, cap - pos, "]}");
        return true;
    }
    if (!strncmp(command, "ble-unpair ", 11)) {
        const char *arg = command + 11;
        if (!strcmp(arg, "all")) {
            pc_mock.bond_count = 0;
        } else {
            for (int i = 0; i < pc_mock.bond_count; ++i) {
                if (!strcmp(pc_mock.bonds[i].bond_id, arg)) {
                    for (int j = i + 1; j < pc_mock.bond_count; ++j)
                        pc_mock.bonds[j - 1] = pc_mock.bonds[j];
                    pc_mock.bond_count--;
                    break;
                }
            }
        }
        snprintf(reply, cap, "unpaired");
        return true;
    }
    if (!strcmp(command, "ble-pair-open")) {
        pc_mock.pair_open = true;
        pc_mock.paired_just_now = false;
        const char *nc = getenv("EPASS_MOCK_BLE_NC");
        pc_mock.nc_pending = nc && nc[0] == '1';
        ++pc_mock.session_id;
        snprintf(reply, cap,
                 "{\"id\":\"020000001234\",\"name\":\"%s\",\"default_name\":\"EPASS-1234\","
                 "\"ticket\":\"AAECAwQFBgcICQoLDA0ODw\",\"expires_in\":120}",
                 pc_mock.alias[0] ? pc_mock.alias : "EPASS-1234");
        return true;
    }
    if (!strcmp(command, "ble-pair-status")) {
        if (pc_mock.paired_just_now) {
            snprintf(reply, cap, "{\"state\":\"paired\",\"bond_id\":\"a1b2c3d4e5f60708\",\"client_name\":\"Phone\"}");
        } else if (pc_mock.pair_open && pc_mock.nc_pending) {
            snprintf(reply, cap,
                     "{\"state\":\"confirm\",\"session_id\":%u,\"code\":\"482913\",\"client_name\":\"Phone\"}",
                     pc_mock.session_id);
        } else if (pc_mock.pair_open) {
            snprintf(reply, cap, "{\"state\":\"waiting\",\"expires_in\":118}");
        } else {
            snprintf(reply, cap, "{\"state\":\"idle\"}");
        }
        return true;
    }
    if (!strncmp(command, "ble-pair-confirm ", 17)) {
        unsigned sid = 0;
        int accept = 0;
        if (sscanf(command + 17, "%u %d", &sid, &accept) == 2 && pc_mock.nc_pending && sid == pc_mock.session_id) {
            pc_mock.nc_pending = false;
            if (accept) {
                pc_mock.pair_open = false;
                pc_mock.paired_just_now = true;
                if (pc_mock.bond_count < BMC_BLE_MAX_BONDS) {
                    bmc_ble_bond_t *b = &pc_mock.bonds[pc_mock.bond_count++];
                    b->slot = pc_mock.bond_count - 1;
                    snprintf(b->bond_id, sizeof(b->bond_id), "a1b2c3d4e5f60708");
                    snprintf(b->name, sizeof(b->name), "Phone");
                    b->created_s = 1765300001u;
                    b->current = true;
                }
            }
            snprintf(reply, cap, accept ? "confirmed" : "rejected");
            return true;
        }
        return false;
    }
    if (!strcmp(command, "ble-pair-close")) {
        pc_mock.pair_open = false;
        pc_mock.nc_pending = false;
        snprintf(reply, cap, "closed");
        return true;
    }
    return false;
}
#endif

static void copy_json_str(const cJSON *obj, const char *key, char *dst, size_t cap)
{
    if (!dst || !cap) return;
    dst[0] = '\0';
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(item) && item->valuestring)
        snprintf(dst, cap, "%s", item->valuestring);
}

bool bmc_ble_get_name(bmc_ble_name_info_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    char reply[512];
    if (!ble_exchange("ble-name", reply, sizeof(reply))) return false;
    cJSON *root = cJSON_Parse(reply);
    if (!root) return false;
    copy_json_str(root, "id", out->id, sizeof(out->id));
    copy_json_str(root, "name", out->alias, sizeof(out->alias));
    if (!out->alias[0]) copy_json_str(root, "alias", out->alias, sizeof(out->alias));
    copy_json_str(root, "default_name", out->default_name, sizeof(out->default_name));
    cJSON_Delete(root);
    return out->default_name[0] != '\0' || out->id[0] != '\0';
}

bool bmc_ble_set_name(const char *alias)
{
    char cmd[96], reply[256];
    if (alias && *alias)
        snprintf(cmd, sizeof(cmd), "ble-name-set %s", alias);
    else
        snprintf(cmd, sizeof(cmd), "ble-name-set");
    return ble_exchange(cmd, reply, sizeof(reply));
}

int bmc_ble_list_bonds(bmc_ble_bond_t out[BMC_BLE_MAX_BONDS])
{
    if (!out) return -1;
    memset(out, 0, sizeof(bmc_ble_bond_t) * BMC_BLE_MAX_BONDS);
    char reply[1024];
    if (!ble_exchange("ble-bonds", reply, sizeof(reply))) return -1;
    cJSON *root = cJSON_Parse(reply);
    if (!root) return -1;
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "bonds");
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(root);
        return -1;
    }
    int count = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, arr) {
        if (count >= BMC_BLE_MAX_BONDS) break;
        if (!cJSON_IsObject(item)) continue;
        bmc_ble_bond_t *b = &out[count];
        const cJSON *slot = cJSON_GetObjectItemCaseSensitive(item, "slot");
        const cJSON *created = cJSON_GetObjectItemCaseSensitive(item, "created_s");
        const cJSON *cur = cJSON_GetObjectItemCaseSensitive(item, "active");
        if (!cur) cur = cJSON_GetObjectItemCaseSensitive(item, "current");
        b->slot = cJSON_IsNumber(slot) ? slot->valueint : count;
        b->created_s = cJSON_IsNumber(created) ? (uint32_t)created->valuedouble : 0;
        b->current = cJSON_IsBool(cur) && cJSON_IsTrue(cur);
        copy_json_str(item, "bond_id", b->bond_id, sizeof(b->bond_id));
        copy_json_str(item, "client_name", b->name, sizeof(b->name));
        if (!b->name[0]) copy_json_str(item, "name", b->name, sizeof(b->name));
        if (b->bond_id[0]) ++count;
    }
    cJSON_Delete(root);
    return count;
}

bool bmc_ble_unpair(const char *bond_id_or_all)
{
    if (!bond_id_or_all || !*bond_id_or_all) return false;
    char cmd[64], reply[128];
    snprintf(cmd, sizeof(cmd), "ble-unpair %s", bond_id_or_all);
    return ble_exchange(cmd, reply, sizeof(reply));
}

bool bmc_ble_pair_open(bmc_ble_pair_open_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    char reply[512];
    if (!ble_exchange("ble-pair-open", reply, sizeof(reply))) return false;
    cJSON *root = cJSON_Parse(reply);
    if (!root) return false;
    copy_json_str(root, "id", out->id, sizeof(out->id));
    copy_json_str(root, "name", out->name, sizeof(out->name));
    copy_json_str(root, "default_name", out->default_name, sizeof(out->default_name));
    copy_json_str(root, "ticket", out->ticket, sizeof(out->ticket));
    const cJSON *exp = cJSON_GetObjectItemCaseSensitive(root, "expires_in");
    out->expires_in = cJSON_IsNumber(exp) ? exp->valueint : 120;
    cJSON_Delete(root);
    return out->id[0] != '\0' && out->ticket[0] != '\0';
}

bool bmc_ble_pair_status(bmc_ble_pair_status_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    char reply[512];
    if (!ble_exchange("ble-pair-status", reply, sizeof(reply))) return false;
    cJSON *root = cJSON_Parse(reply);
    if (!root) return false;
    char st[24];
    copy_json_str(root, "state", st, sizeof(st));
    if (!strcmp(st, "waiting")) out->state = BMC_BLE_PAIR_WAITING;
    else if (!strcmp(st, "confirm")) out->state = BMC_BLE_PAIR_CONFIRM;
    else if (!strcmp(st, "paired")) out->state = BMC_BLE_PAIR_PAIRED;
    else out->state = BMC_BLE_PAIR_IDLE;

    const cJSON *sid = cJSON_GetObjectItemCaseSensitive(root, "session_id");
    const cJSON *exp = cJSON_GetObjectItemCaseSensitive(root, "expires_in");
    out->session_id = cJSON_IsNumber(sid) ? (uint32_t)sid->valuedouble : 0;
    out->expires_in = cJSON_IsNumber(exp) ? exp->valueint : 0;
    copy_json_str(root, "code", out->code, sizeof(out->code));
    copy_json_str(root, "client_name", out->client_name, sizeof(out->client_name));
    copy_json_str(root, "bond_id", out->bond_id, sizeof(out->bond_id));
    cJSON_Delete(root);
    return true;
}

bool bmc_ble_pair_confirm(uint32_t session_id, bool accept)
{
    char cmd[64], reply[128];
    snprintf(cmd, sizeof(cmd), "ble-pair-confirm %u %d", session_id, accept ? 1 : 0);
    return ble_exchange(cmd, reply, sizeof(reply));
}

bool bmc_ble_pair_close(void)
{
    char reply[128];
    return ble_exchange("ble-pair-close", reply, sizeof(reply));
}

void bmc_ble_factory_reset(void)
{
    (void)bmc_ble_unpair("all");
    (void)bmc_ble_set_name("");
    streetpass_factory_reset();
}
