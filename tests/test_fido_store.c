#define _POSIX_C_SOURCE 200809L

#include "fido/fido_store.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static size_t build_cred(uint8_t *out, uint32_t sign_count, const char *rp,
                         const char *user, const uint8_t *uid, size_t uid_len)
{
    size_t used = 0U;
    out[used++] = 0x46;
    out[used++] = 0x49;
    out[used++] = 0x44;
    out[used++] = 0x31;
    out[used++] = 1;
    out[used++] = 0;
    out[used++] = (uint8_t)(sign_count & 0xffU);
    out[used++] = (uint8_t)((sign_count >> 8) & 0xffU);
    out[used++] = (uint8_t)((sign_count >> 16) & 0xffU);
    out[used++] = (uint8_t)((sign_count >> 24) & 0xffU);
    memset(out + used, 0x11, 32U);
    used += 32U;
    memset(out + used, 0x22, 32U);
    used += 32U;
    out[used++] = (uint8_t)strlen(rp);
    memcpy(out + used, rp, strlen(rp));
    used += strlen(rp);
    out[used++] = (uint8_t)strlen(user);
    memcpy(out + used, user, strlen(user));
    used += strlen(user);
    out[used++] = (uint8_t)uid_len;
    memcpy(out + used, uid, uid_len);
    used += uid_len;
    return used;
}

static void write_cred_file(const char *dir, const char *name,
                            const uint8_t *data, size_t length)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *file = fopen(path, "wb");
    assert(file != NULL);
    assert(fwrite(data, 1U, length, file) == length);
    fclose(file);
}

static void test_fido_store(void)
{
    uint8_t buffer[FIDO_STORE_MAX_FILE_BYTES];
    uint8_t user_id[3] = {1, 2, 3};
    size_t length;
    fido_store_key_t key;
    fido_store_key_t *keys = NULL;
    char dir[] = "/tmp/fido_store_test_XXXXXX";
    char tar_path[128];
    char error[256];

    assert(fido_store_name_is_cred(
        "abcdef0123456789abcdef0123456789"
        "abcdef0123456789abcdef0123456789"));
    assert(!fido_store_name_is_cred("abc"));
    assert(!fido_store_name_is_cred(
        "ABCDEF0123456789ABCDEF0123456789"
        "ABCDEF0123456789ABCDEF0123456789"));
    assert(!fido_store_name_is_cred(
        "abcdef0123456789abcdef0123456789"
        "abcdef0123456789abcdef012345678"));

    length = build_cred(buffer, 42U, "webauthn.io", "alice", user_id, 3U);
    assert(fido_store_parse(buffer, length, &key) == 0);
    assert(key.sign_count == 42U);
    assert(strcmp(key.rp_id, "webauthn.io") == 0);
    assert(strcmp(key.user_name, "alice") == 0);
    assert(key.user_id_len == 3U && key.user_id[0] == 1);
    assert(fido_store_parse(buffer, length - 2U, &key) != 0);
    buffer[0] ^= 0xffU;
    assert(fido_store_parse(buffer, length, &key) != 0);
    buffer[0] ^= 0xffU;

    assert(mkdtemp(dir) != NULL);
    snprintf(tar_path, sizeof(tar_path), "%s.tar", dir);
    length = build_cred(buffer, 1U, "zebra.example", "bob", user_id, 3U);
    write_cred_file(dir,
        "1111111111111111111111111111111111111111111111111111111111111111",
        buffer, length);
    length = build_cred(buffer, 2U, "apple.example", "carol", user_id, 3U);
    write_cred_file(dir,
        "2222222222222222222222222222222222222222222222222222222222222222",
        buffer, length);
    write_cred_file(dir, "not_a_cred", buffer, length);

    assert(fido_store_list(dir, &keys) == 2);
    assert(strcmp(keys[0].rp_id, "apple.example") == 0);
    assert(strcmp(keys[1].rp_id, "zebra.example") == 0);
    assert(keys[0].cred_id[0] == 0x22 && keys[1].cred_id[0] == 0x11);

    assert(fido_store_export(dir, tar_path, error, sizeof(error)) == 2);

    assert(fido_store_delete(dir, &keys[0], error, sizeof(error)) == 0);
    free(keys);
    assert(fido_store_list(dir, &keys) == 1);
    free(keys);

    assert(fido_store_import(dir, tar_path, error, sizeof(error)) == 2);
    assert(fido_store_list(dir, &keys) == 2);
    assert(strcmp(keys[0].rp_id, "apple.example") == 0);
    free(keys);

    assert(fido_store_list("/nonexistent_fido_dir", &keys) == 0);
    assert(keys == NULL);
    assert(fido_store_import(dir, "/nonexistent.tar", error, sizeof(error)) < 0);

    char command[256];
    snprintf(command, sizeof(command), "rm -rf %s %s", dir, tar_path);
    assert(system(command) == 0);
}

int main(void)
{
    test_fido_store();
    return 0;
}
