#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "system/streetpass.h"
#include "system/streetpass_badges.h"
#include "system/badge_library.h"
#include "system/bmc_ble_ctrl.h"
#include "utils/cJSON.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#include <epass_pass_inbox.h>

#ifndef EPASS_PC_TARGET
#include <sys/file.h>
#define BMC_BLE_SYSFS    "/sys/class/power_supply/epass-bmc/ble_request"
#define BMC_UNREAD_SYSFS "/sys/class/power_supply/epass-bmc/ble_pass_unread"
#define BMC_BLE_LOCK     "/run/epble.lock"
#endif

static size_t sanitize_utf8(const char *in, size_t max_bytes, char *out)
{
    if (!in) { out[0] = '\0'; return 0; }
    size_t pos = 0, out_len = 0, in_len = strlen(in);
    while (pos < in_len) {
        unsigned char c = (unsigned char)in[pos];
        size_t need = 0;
        if (c >= 0x20 && c < 0x7f) need = 1;
        else if (c >= 0xc2 && c <= 0xdf) need = 2;
        else if (c >= 0xe0 && c <= 0xef) need = 3;
        else if (c >= 0xf0 && c <= 0xf4) need = 4;
        else { ++pos; continue; }
        if (pos + need > in_len) break;
        bool ok = true;
        for (size_t k = 1; k < need; ++k) {
            if (((unsigned char)in[pos + k] & 0xc0u) != 0x80u) { ok = false; break; }
        }
        if (!ok) { ++pos; continue; }
        if (out_len + need > max_bytes) break;
        memcpy(out + out_len, in + pos, need);
        out_len += need;
        pos += need;
    }
    out[out_len] = '\0';
    return out_len;
}

int streetpass_preset_count(void)
{
    return sizeof(sp_badges) / sizeof(sp_badges[0]);
}

static unsigned preset_index(unsigned id)
{
    return id < (unsigned)streetpass_preset_count() ? id : 0;
}

const char *streetpass_preset_name(unsigned style_idx)
{
    return sp_badges[preset_index(style_idx)].name;
}

static void build_preset_emblem(unsigned style, uint16_t pal[4], uint8_t px[256])
{
    unsigned i = preset_index(style);
    memcpy(pal, sp_badges[i].palette, sizeof(sp_badges[i].palette));
    memcpy(px, sp_badges[i].pixels, sizeof(sp_badges[i].pixels));
}

static int b64_val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static size_t b64_decode(const char *s, size_t slen, uint8_t *out, size_t cap)
{
    if (!s || !slen || (slen & 3u)) return 0;
    size_t o = 0;
    for (size_t i = 0; i < slen; i += 4u) {
        int a = b64_val(s[i]), b = b64_val(s[i + 1]);
        int c = s[i + 2] == '=' ? -2 : b64_val(s[i + 2]);
        int d = s[i + 3] == '=' ? -2 : b64_val(s[i + 3]);
        if (a < 0 || b < 0 || c == -1 || d == -1 ||
            (c == -2 && d != -2) || ((c == -2 || d == -2) && i + 4u != slen))
            return 0;
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) |
                     ((uint32_t)(c > 0 ? c : 0) << 6) | (uint32_t)(d > 0 ? d : 0);
        if (o >= cap) return 0;
        out[o++] = (uint8_t)(v >> 16);
        if (c != -2) { if (o >= cap) return 0; out[o++] = (uint8_t)(v >> 8); }
        if (d != -2) { if (o >= cap) return 0; out[o++] = (uint8_t)v; }
    }
    return o;
}

static size_t b64_encode(const uint8_t *src, size_t len, char *dst, size_t cap)
{
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t need = ((len + 2u) / 3u) * 4u;
    if (cap < need + 1u) return 0;
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3u) {
        uint32_t v = (uint32_t)src[i] << 16;
        if (i + 1u < len) v |= (uint32_t)src[i + 1u] << 8;
        if (i + 2u < len) v |= (uint32_t)src[i + 2u];
        dst[o++] = tbl[(v >> 18) & 63u];
        dst[o++] = tbl[(v >> 12) & 63u];
        dst[o++] = (i + 1u < len) ? tbl[(v >> 6) & 63u] : '=';
        dst[o++] = (i + 2u < len) ? tbl[v & 63u] : '=';
    }
    dst[o] = '\0';
    return o;
}

size_t streetpass_bio_limit(const streetpass_card_t *card)
{
    return card->icon_kind == 1 ? 153u : sizeof(card->bio) - 1;
}

static size_t pack_card_frame(const uint8_t peer_id[8], const streetpass_card_t *card,
                              uint8_t out_frame[480])
{
    char clean_name[49], clean_bio[241];
    size_t nlen = sanitize_utf8(card->name, 48, clean_name);
    size_t blen = sanitize_utf8(card->bio, streetpass_bio_limit(card), clean_bio);
    if (!nlen || nlen != strlen(card->name) || blen != strlen(card->bio)) return 0;

    uint8_t raw_body[468];
    size_t rlen = 0;
    raw_body[rlen++] = card->icon_kind ? 1u : 0u;
    raw_body[rlen++] = (uint8_t)nlen;
    raw_body[rlen++] = (uint8_t)blen;
    memcpy(raw_body + rlen, clean_name, nlen); rlen += nlen;
    memcpy(raw_body + rlen, clean_bio, blen);  rlen += blen;
    if (card->icon_kind) {
        for (int i = 0; i < 4; ++i) {
            raw_body[rlen++] = (uint8_t)(card->palette[i] & 0xffu);
            raw_body[rlen++] = (uint8_t)(card->palette[i] >> 8);
        }
        memcpy(raw_body + rlen, card->pixels, 256);
        rlen += 256;
    } else {
        raw_body[rlen++] = (uint8_t)(card->preset_id & 0xffu);
        raw_body[rlen++] = (uint8_t)(card->preset_id >> 8);
    }

    uint8_t def_body[512];
    uint8_t flags = 0;
    const uint8_t *body = raw_body;
    size_t body_len = rlen;
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK) {
        zs.next_in = raw_body;
        zs.avail_in = (uInt)rlen;
        zs.next_out = def_body;
        zs.avail_out = sizeof(def_body);
        if (deflate(&zs, Z_FINISH) == Z_STREAM_END && zs.total_out < rlen) {
            flags = 0x02u;
            body = def_body;
            body_len = zs.total_out;
        }
        deflateEnd(&zs);
    }

    out_frame[0] = 0x02u;
    out_frame[1] = flags;
    memcpy(out_frame + 2, peer_id, 8);
    memcpy(out_frame + 10, body, body_len);
    size_t flen = 10u + body_len + 2u;
    uint16_t crc = pass_crc16(out_frame, flen - 2u);
    out_frame[flen - 2u] = (uint8_t)(crc & 0xffu);
    out_frame[flen - 1u] = (uint8_t)(crc >> 8);
    return flen;
}

static enum pass_result unpack_card_frame(const uint8_t *frame, size_t flen, streetpass_card_t *out)
{
    uint8_t body[468];
    enum pass_result result = pass_decode_body(frame, flen, body);
    if (result != PASS_OK) return result;
    uint8_t icon_kind = body[0], nlen = body[1], blen = body[2];

    memset(out, 0, sizeof(*out));
    for (int i = 0; i < 8; ++i)
        snprintf(out->peer_id + i * 2, 3, "%02x", frame[2 + i]);
    out->awake = (frame[1] & 0x01u) != 0;

    char tmp_n[49], tmp_b[241];
    memcpy(tmp_n, body + 3, nlen); tmp_n[nlen] = '\0';
    memcpy(tmp_b, body + 3 + nlen, blen); tmp_b[blen] = '\0';
    sanitize_utf8(tmp_n, 48, out->name);
    sanitize_utf8(tmp_b, 240, out->bio);
    if (!out->name[0]) return PASS_INVALID_BODY;

    const uint8_t *icon = body + 3 + nlen + blen;
    out->icon_kind = icon_kind;
    if (icon_kind == 1u) {
        for (int i = 0; i < 4; ++i)
            out->palette[i] = (uint16_t)icon[i * 2] | ((uint16_t)icon[i * 2 + 1] << 8);
        memcpy(out->pixels, icon + 8, 256);
    } else {
        out->preset_id = (uint16_t)icon[0] | ((uint16_t)icon[1] << 8);
        build_preset_emblem(out->preset_id, out->palette, out->pixels);
    }
    return PASS_OK;
}

#ifndef EPASS_PC_TARGET
static bool sp_ble_exchange(const char *command, char *reply, size_t cap)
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
    bool init, enabled, confirmed;
    streetpass_mode_t mode;
    uint8_t own_frame[480], staged[480];
    size_t own_len;
} pc_sp;

static void pc_sp_init(void)
{
    if (pc_sp.init) return;
    pc_sp.init = true;
    pc_sp.mode = SP_MODE_AUTO;
    if (getenv("EPASS_STREETPASS_NEW")) return;
    pc_sp.enabled = pc_sp.confirmed = true;
    streetpass_card_t c = {0};
    snprintf(c.name, sizeof(c.name), "阿米娅博士");
    snprintf(c.bio, sizeof(c.bio), "官服 Amiya#1234 · 漫展擦身扩列中！");
    c.icon_kind = 1;
    build_preset_emblem(0, c.palette, c.pixels);
    uint8_t pid[8] = {0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0};
    pc_sp.own_len = pack_card_frame(pid, &c, pc_sp.own_frame);
}

static bool sp_ble_exchange(const char *command, char *reply, size_t cap)
{
    pc_sp_init();
    const char *mstr = pc_sp.mode == SP_MODE_AWAKE ? "awake" : "auto";
    if (!strcmp(command, "ble-pass-status")) {
        snprintf(reply, cap,
                 "{\"mode\":\"%s\",\"configured\":%s,\"enabled\":%s,\"confirmed\":%s,\"peer_id\":\"123456789abcdef0\","
                 "\"rf\":\"%s\",\"unread\":0}",
                 mstr, pc_sp.own_len ? "true" : "false",
                 pc_sp.enabled ? "true" : "false", pc_sp.confirmed ? "true" : "false",
                 pc_sp.enabled && pc_sp.own_len ? "L1" : "off");
        return true;
    }
    if (!strcmp(command, "ble-pass-get")) {
        char b64[648] = "";
        if (pc_sp.own_len) b64_encode(pc_sp.own_frame, pc_sp.own_len, b64, sizeof(b64));
        snprintf(reply, cap, "{\"mode\":\"%s\",\"configured\":%s,\"b64\":\"%s\"}",
                 mstr, pc_sp.own_len ? "true" : "false", b64);
        return true;
    }
    if (!strcmp(command, "ble-pass-reset")) {
        pc_sp.own_len = 0;
        pc_sp.enabled = pc_sp.confirmed = false;
        pc_sp.mode = SP_MODE_AUTO;
        return sp_ble_exchange("ble-pass-status", reply, cap);
    }
    if (!strncmp(command, "ble-pass-enable ", 16)) {
        if (!strcmp(command + 16, "on confirm")) pc_sp.confirmed = true;
        bool enabled = strcmp(command + 16, "off") != 0;
        if (enabled && !pc_sp.confirmed) return false;
        pc_sp.enabled = enabled;
        return sp_ble_exchange("ble-pass-status", reply, cap);
    }
    if (!strncmp(command, "ble-pass-mode ", 14)) {
        pc_sp.mode = !strcmp(command + 14, "awake") ? SP_MODE_AWAKE : SP_MODE_AUTO;
        return sp_ble_exchange("ble-pass-status", reply, cap);
    }
    if (!strncmp(command, "ble-pass-put ", 13)) {
        unsigned long off = strtoul(command + 13, NULL, 10);
        const char *sp = strchr(command + 13, ' ');
        if (!sp) return false;
        if (!strncmp(sp + 1, "b64:", 4)) {
            uint8_t chunk[256];
            size_t clen = b64_decode(sp + 5, strlen(sp + 5), chunk, sizeof(chunk));
            if (!clen || off + clen > sizeof(pc_sp.own_frame)) return false;
            memcpy(pc_sp.staged + off, chunk, clen);
        }
        snprintf(reply, cap, "{\"staged\":1}");
        return true;
    }
    if (!strncmp(command, "ble-pass-commit ", 16)) {
        size_t len = (size_t)strtoul(command + 16, NULL, 10);
        if (!len || len > sizeof(pc_sp.own_frame)) return false;
        memcpy(pc_sp.own_frame, pc_sp.staged, len);
        pc_sp.own_len = len;
        return sp_ble_exchange("ble-pass-status", reply, cap);
    }
    if (!strncmp(command, "ble-pass-pop", 12)) {
#ifdef STREETPASS_TEST
        extern bool test_pass_pop(unsigned ack, char *reply, size_t cap);
        return test_pass_pop((unsigned)strtoul(command + 12, NULL, 10), reply, cap);
#else
        snprintf(reply, cap, "{\"unread\":0,\"items\":[]}");
        return true;
#endif
    }
    snprintf(reply, cap, "{}");
    return true;
}
#endif

static void ensure_store_dir(void)
{
#ifndef EPASS_PC_TARGET
    (void)mkdir("/root/.epass", 0700);
#endif
    (void)mkdir(SP_STORE_DIR, 0700);
}

static bool hex_to_bytes(const char *hex, uint8_t *out, size_t nbytes)
{
    if (!hex || strlen(hex) < nbytes * 2u) return false;
    for (size_t i = 0; i < nbytes; ++i) {
        char c0 = hex[i * 2], c1 = hex[i * 2 + 1];
        unsigned hi, lo;
        if (c0 >= '0' && c0 <= '9') hi = (unsigned)(c0 - '0');
        else if (c0 >= 'a' && c0 <= 'f') hi = (unsigned)(c0 - 'a' + 10);
        else if (c0 >= 'A' && c0 <= 'F') hi = (unsigned)(c0 - 'A' + 10);
        else return false;
        if (c1 >= '0' && c1 <= '9') lo = (unsigned)(c1 - '0');
        else if (c1 >= 'a' && c1 <= 'f') lo = (unsigned)(c1 - 'a' + 10);
        else if (c1 >= 'A' && c1 <= 'F') lo = (unsigned)(c1 - 'A' + 10);
        else return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static uint32_t json_unsigned(const cJSON *obj, const char *key, uint32_t fallback)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= UINT32_MAX
        ? (uint32_t)v->valuedouble : fallback;
}

static bool parse_inbox_line(const char *line, streetpass_card_t *out, bool *delta)
{
    cJSON *root = cJSON_Parse(line);
    if (!root) return false;
    memset(out, 0, sizeof(*out));
    cJSON *pid = cJSON_GetObjectItemCaseSensitive(root, "peer_id");
    cJSON *name = cJSON_GetObjectItemCaseSensitive(root, "name");
    cJSON *bio = cJSON_GetObjectItemCaseSensitive(root, "bio");
    if (!cJSON_IsString(pid) || !pid->valuestring || !cJSON_IsString(name) || !name->valuestring) {
        cJSON_Delete(root);
        return false;
    }
    snprintf(out->peer_id, sizeof(out->peer_id), "%s", pid->valuestring);
    sanitize_utf8(name->valuestring, 48, out->name);
    if (cJSON_IsString(bio) && bio->valuestring)
        sanitize_utf8(bio->valuestring, 240, out->bio);

    cJSON *span = cJSON_GetObjectItemCaseSensitive(root, "span_m");
    cJSON *rssi = cJSON_GetObjectItemCaseSensitive(root, "rssi");
    cJSON *awake = cJSON_GetObjectItemCaseSensitive(root, "awake");
    cJSON *ik = cJSON_GetObjectItemCaseSensitive(root, "icon_kind");
    *delta = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "delta"));
    out->ts = json_unsigned(root, "ts", 0);
    out->count = json_unsigned(root, "count", 1);
    out->unread = json_unsigned(root, "unread", 0);
    out->last_seq = json_unsigned(root, "last_seq", 0);
    out->last_count = json_unsigned(root, "last_count", 0);
    out->span_m = cJSON_IsNumber(span) && span->valueint > 0 ? (uint32_t)span->valueint : 0;
    out->rssi = cJSON_IsNumber(rssi) ? rssi->valueint : -65;
    out->awake = cJSON_IsNumber(awake) ? (awake->valueint != 0) : cJSON_IsTrue(awake);
    out->icon_kind = cJSON_IsNumber(ik) ? (uint8_t)ik->valueint : 0;

    if (out->icon_kind == 1) {
        cJSON *pal = cJSON_GetObjectItemCaseSensitive(root, "palette");
        cJSON *px = cJSON_GetObjectItemCaseSensitive(root, "pixels");
        bool ok = cJSON_IsArray(pal) && cJSON_GetArraySize(pal) == 4 &&
                  cJSON_IsString(px) && px->valuestring &&
                  hex_to_bytes(px->valuestring, out->pixels, 256);
        if (ok) {
            for (int i = 0; i < 4; ++i)
                out->palette[i] = (uint16_t)cJSON_GetArrayItem(pal, i)->valueint;
        } else {
            build_preset_emblem(0, out->palette, out->pixels);
        }
    } else {
        cJSON *pr = cJSON_GetObjectItemCaseSensitive(root, "preset_id");
        out->preset_id = cJSON_IsNumber(pr) ? (uint16_t)pr->valueint : 0;
        build_preset_emblem(out->preset_id, out->palette, out->pixels);
    }
    cJSON_Delete(root);
    return out->name[0] != '\0';
}

static bool save_inbox_cards(const streetpass_card_t *cards, int count, int dir)
{
    ensure_store_dir();
    const char *tmp_path = SP_STORE_DIR "/inbox.jsonl.tmp";
    FILE *f = fopen(tmp_path, "w");
    if (!f) return false;

    bool ok = true;
    for (int i = 0; i < count; ++i) {
        const streetpass_card_t *c = &cards[i];
        cJSON *obj = cJSON_CreateObject();
        if (!obj) { ok = false; break; }
        ok = cJSON_AddStringToObject(obj, "peer_id", c->peer_id) &&
             cJSON_AddStringToObject(obj, "name", c->name) &&
             cJSON_AddStringToObject(obj, "bio", c->bio) &&
             cJSON_AddNumberToObject(obj, "ts", c->ts) &&
             cJSON_AddNumberToObject(obj, "count", c->count) &&
             cJSON_AddNumberToObject(obj, "unread", c->unread) &&
             cJSON_AddNumberToObject(obj, "last_seq", c->last_seq) &&
             cJSON_AddNumberToObject(obj, "last_count", c->last_count) &&
             cJSON_AddNumberToObject(obj, "span_m", c->span_m) &&
             cJSON_AddNumberToObject(obj, "rssi", c->rssi) &&
             cJSON_AddNumberToObject(obj, "awake", c->awake ? 1 : 0) &&
             cJSON_AddNumberToObject(obj, "icon_kind", c->icon_kind);
        if (ok && c->icon_kind == 1) {
            cJSON *pal = cJSON_AddArrayToObject(obj, "palette");
            ok = pal != NULL;
            for (int k = 0; ok && k < 4; ++k)
                ok = cJSON_AddItemToArray(pal, cJSON_CreateNumber(c->palette[k]));
            char px_hex[513];
            for (int k = 0; k < 256; ++k)
                snprintf(px_hex + k * 2, 3, "%02x", c->pixels[k]);
            ok = ok && cJSON_AddStringToObject(obj, "pixels", px_hex);
        } else {
            ok = ok && cJSON_AddNumberToObject(obj, "preset_id", c->preset_id);
        }
        char *printed = ok ? cJSON_PrintUnformatted(obj) : NULL;
        ok = printed && fprintf(f, "%s\n", printed) >= 0;
        free(printed);
        cJSON_Delete(obj);
        if (!ok) break;
    }
    return pass_publish(f, ok, "inbox.jsonl.tmp", "inbox.jsonl", dir);
}

static uint32_t add_count(uint32_t a, uint32_t b)
{
    return UINT32_MAX - a < b ? UINT32_MAX : a + b;
}

static int merge_encounter(streetpass_card_t *cards, int n, streetpass_card_t *entry, bool delta)
{
    int old = 0;
    while (old < n && strcmp(cards[old].peer_id, entry->peer_id)) ++old;
    if (delta) {
        entry->last_count = entry->count;
        entry->unread = entry->count;
    }
    if (old < n) {
        streetpass_card_t *prev = &cards[old];
        if (delta) {
            // 上次写盘后 ACK 可能丢失。相同记录重发时只累计新增的偶遇次数。
            uint32_t extra = entry->count;
            if (entry->last_seq && entry->last_seq == prev->last_seq && entry->ts == prev->ts)
                extra = extra > prev->last_count ? extra - prev->last_count : 0;
            entry->count = add_count(prev->count, extra);
            entry->unread = add_count(prev->unread, extra);
        } else {
            if (prev->count > entry->count) entry->count = prev->count;
            if (prev->unread > entry->unread) entry->unread = prev->unread;
        }
        if (prev->rssi > entry->rssi) entry->rssi = prev->rssi;
        if (prev->ts > entry->ts) {
            prev->count = entry->count;
            prev->unread = entry->unread;
            prev->rssi = entry->rssi;
            return n;
        }
        memmove(cards + old, cards + old + 1, (n - old - 1) * sizeof(*cards));
        --n;
    }
    // 同一秒收到的增量放在前面。重读已排序的快照时保持原顺序。
    int pos = 0;
    while (pos < n && (cards[pos].ts > entry->ts || (!delta && cards[pos].ts == entry->ts))) ++pos;
    if (pos == STREETPASS_MAX_INBOX) return n;
    if (n < STREETPASS_MAX_INBOX) ++n;
    memmove(cards + pos + 1, cards + pos, (n - pos - 1) * sizeof(*cards));
    cards[pos] = *entry;
    return n;
}

static int read_inbox(streetpass_card_t *cards, bool strict)
{
    FILE *f = fopen(SP_STORE_DIR "/inbox.jsonl", "r");
    if (!f) return errno == ENOENT ? 0 : -1;
    int n = 0;
    char line[2048];
    while (fgets(line, sizeof(line), f)) {
        streetpass_card_t parsed;
        bool delta;
        if (parse_inbox_line(line, &parsed, &delta))
            n = merge_encounter(cards, n, &parsed, delta);
        else if (strict) {
            // Never overwrite unreadable history, including cJSON allocation failures.
            n = -1;
            break;
        }
    }
    if (ferror(f)) n = -1;
    fclose(f);
    return n;
}

int streetpass_load_inbox(streetpass_card_t *out, int max_items)
{
    if (!out || max_items <= 0) return 0;
    streetpass_card_t *cards = max_items >= STREETPASS_MAX_INBOX
        ? out : malloc(STREETPASS_MAX_INBOX * sizeof(*cards));
    if (!cards) return 0;
    int n = read_inbox(cards, false);
    if (n < 0) n = 0;
    if (n > max_items) n = max_items;
    if (cards != out) {
        memcpy(out, cards, n * sizeof(*cards));
        free(cards);
    }
    return n;
}

uint32_t streetpass_unread_count(void)
{
    streetpass_card_t *cards = malloc(STREETPASS_MAX_INBOX * sizeof(*cards));
    if (!cards) return 0;
    int n = read_inbox(cards, false);
    uint32_t unread = 0;
    for (int i = 0; i < n; ++i)
        unread = add_count(unread, cards[i].unread);
    free(cards);
    return unread;
}

bool streetpass_mark_read(streetpass_card_t *cards, int total, int first, int rows)
{
    if (!cards || total < 0 || total > STREETPASS_MAX_INBOX || first < 0 || first >= total || rows < 1)
        return false;
    if (rows > total - first) rows = total - first;
    bool changed = false;
    for (int i = first; i < first + rows; ++i) {
        if (cards[i].unread) changed = true;
    }
    if (!changed) return true;

    // 翻页前 epnbmc 可能已追加记录，不能用旧页面覆盖名册。
    streetpass_card_t *latest = malloc(STREETPASS_MAX_INBOX * sizeof(*latest));
    if (!latest) return false;
    int dir = pass_lock_store(SP_STORE_DIR);
    if (dir < 0) { free(latest); return false; }
    int n = read_inbox(latest, true);
    for (int i = first; i < first + rows; ++i) {
        for (int j = 0; j < n; ++j) {
            if (strcmp(latest[j].peer_id, cards[i].peer_id)) continue;
            if (latest[j].count >= cards[i].count) {
                uint32_t newer = latest[j].count - cards[i].count;
                if (latest[j].unread > newer) latest[j].unread = newer;
            }
            break;
        }
    }
    bool ok = n >= 0 && save_inbox_cards(latest, n, dir);
    close(dir);
    free(latest);
    if (ok) {
        for (int i = first; i < first + rows; ++i) cards[i].unread = 0;
    }
    return ok;
}

int streetpass_peek_bmc_unread(void)
{
#ifndef EPASS_PC_TARGET
    FILE *f = fopen(BMC_UNREAD_SYSFS, "r");
    if (!f) return -1;
    unsigned val = 0;
    int ok = fscanf(f, "%u", &val) == 1;
    fclose(f);
    return ok ? (int)val : -1;
#else
    return 0;
#endif
}

int streetpass_sync_inbox(void)
{
    streetpass_card_t *cards = malloc(STREETPASS_MAX_INBOX * sizeof(*cards));
    if (!cards) return -1;
    ensure_store_dir();
    int dir = pass_lock_store(SP_STORE_DIR);
    if (dir < 0) { free(cards); return -1; }
    int total = read_inbox(cards, true);
    int synced = 0;
    uint32_t ack = 0;
    char cmd[64], reply[2048];
    if (total < 0) goto failed;
    for (int round = 0; round < 128; ++round) {
        snprintf(cmd, sizeof(cmd), "ble-pass-pop %u", ack);
        if (!sp_ble_exchange(cmd, reply, sizeof(reply))) goto failed;
        cJSON *root = cJSON_Parse(reply);
        cJSON *items = cJSON_GetObjectItemCaseSensitive(root, "items");
        if (!cJSON_IsArray(items)) {
            cJSON_Delete(root);
            goto failed;
        }
        int batch = 0;
        uint32_t next = ack;
        cJSON *it;
        cJSON_ArrayForEach(it, items) {
            uint32_t seq = json_unsigned(it, "seq", 0);
            uint32_t ts = json_unsigned(it, "ts", 0);
            cJSON *jb64 = cJSON_GetObjectItemCaseSensitive(it, "b64");
            if (seq <= next || !cJSON_IsString(jb64) || !jb64->valuestring) break;

            uint8_t frame[480];
            size_t flen = b64_decode(jb64->valuestring, strlen(jb64->valuestring), frame, sizeof(frame));
            streetpass_card_t incoming;
            enum pass_result result = unpack_card_frame(frame, flen, &incoming);
            if (result == PASS_RETRY) break;
            if (result == PASS_INVALID_BODY) {
                if (!pass_quarantine(dir, seq, ts, frame, flen)) break;
                next = seq;
                continue;
            }
            // Preserve the original fallback timestamp across ACK retries.
            if (!ts) {
                for (int i = 0; i < total; ++i)
                    if (cards[i].last_seq == seq && !strcmp(cards[i].peer_id, incoming.peer_id))
                        ts = cards[i].ts;
            }
            incoming.ts = ts ? ts : (uint32_t)time(NULL);
            incoming.count = json_unsigned(it, "count", 1);
            incoming.span_m = json_unsigned(it, "span_m", 0);
            incoming.last_seq = seq;
            cJSON *rssi = cJSON_GetObjectItemCaseSensitive(it, "rssi");
            incoming.rssi = cJSON_IsNumber(rssi) ? rssi->valueint : -65;
            total = merge_encounter(cards, total, &incoming, true);
            ++batch;
            next = seq;
        }
        bool complete = it == NULL;
        cJSON_Delete(root);
        // Preserve the entire uncommitted batch for redelivery on any failure.
        if (!complete || (batch && !save_inbox_cards(cards, total, dir))) goto failed;
        synced += batch;
        if (next == ack) break;
        ack = next;
    }
    goto done;
failed:
    if (!synced) synced = -1;
done:
    close(dir);
    free(cards);
    return synced;
}

bool streetpass_get_status(streetpass_status_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->mode = SP_MODE_AUTO;
    snprintf(out->rf, sizeof(out->rf), "off");

    char reply[1024];
    if (!sp_ble_exchange("ble-pass-status", reply, sizeof(reply))) return false;
    cJSON *root = cJSON_Parse(reply);
    if (!root) return false;

    cJSON *m = cJSON_GetObjectItemCaseSensitive(root, "mode");
    cJSON *cfg = cJSON_GetObjectItemCaseSensitive(root, "configured");
    cJSON *confirmed = cJSON_GetObjectItemCaseSensitive(root, "confirmed");
    cJSON *enabled = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    cJSON *pid = cJSON_GetObjectItemCaseSensitive(root, "peer_id");
    cJSON *rf = cJSON_GetObjectItemCaseSensitive(root, "rf");
    cJSON *unr = cJSON_GetObjectItemCaseSensitive(root, "unread");

    if (!cJSON_IsString(m) || !cJSON_IsBool(cfg) || !cJSON_IsBool(enabled) || !cJSON_IsBool(confirmed)) {
        cJSON_Delete(root);
        return false;
    }
    if (!strcmp(m->valuestring, "awake")) out->mode = SP_MODE_AWAKE;
    out->enabled = cJSON_IsTrue(enabled);
    out->configured = cJSON_IsTrue(cfg);
    out->confirmed = cJSON_IsTrue(confirmed);
    if (cJSON_IsString(pid) && pid->valuestring)
        snprintf(out->peer_id, sizeof(out->peer_id), "%s", pid->valuestring);
    if (cJSON_IsString(rf) && rf->valuestring)
        snprintf(out->rf, sizeof(out->rf), "%s", rf->valuestring);
    if (cJSON_IsNumber(unr) && unr->valueint >= 0)
        out->bmc_unread = (uint32_t)unr->valueint;
    cJSON_Delete(root);

    streetpass_card_t *tmp = calloc(STREETPASS_MAX_INBOX, sizeof(*tmp));
    if (tmp) {
        out->inbox_total = streetpass_load_inbox(tmp, STREETPASS_MAX_INBOX);
        free(tmp);
    }
    return true;
}

bool streetpass_set_enabled(bool enabled, bool confirm)
{
    char reply[1024];
    const char *cmd = !enabled ? "ble-pass-enable off" :
                      confirm ? "ble-pass-enable on confirm" : "ble-pass-enable on";
    return sp_ble_exchange(cmd, reply, sizeof(reply));
}

bool streetpass_set_mode(streetpass_mode_t mode)
{
    char reply[1024];
    const char *cmd = mode == SP_MODE_AWAKE ? "ble-pass-mode awake" : "ble-pass-mode auto";
    return sp_ble_exchange(cmd, reply, sizeof(reply));
}

bool streetpass_get_own_card(streetpass_card_t *out)
{
    if (!out) return false;
    char reply[1024];
    if (!sp_ble_exchange("ble-pass-get", reply, sizeof(reply))) return false;
    cJSON *root = cJSON_Parse(reply);
    if (!root) return false;
    cJSON *cfg = cJSON_GetObjectItemCaseSensitive(root, "configured");
    cJSON *jb64 = cJSON_GetObjectItemCaseSensitive(root, "b64");
    bool ok = false;
    if (cJSON_IsTrue(cfg) && cJSON_IsString(jb64) && jb64->valuestring) {
        uint8_t frame[480];
        size_t flen = b64_decode(jb64->valuestring, strlen(jb64->valuestring), frame, sizeof(frame));
        ok = unpack_card_frame(frame, flen, out) == PASS_OK;
    }
    cJSON_Delete(root);
    return ok;
}

static bool load_or_generate_peer_id(uint8_t out_id[8], bool force_rotate)
{
    ensure_store_dir();
    const char *path = SP_STORE_DIR "/peer_id";
    if (!force_rotate) {
        FILE *f = fopen(path, "r");
        char hex[32] = {0};
        if (f && fgets(hex, sizeof(hex), f)) {
            fclose(f);
            if (hex_to_bytes(hex, out_id, 8)) {
                bool non_zero = false;
                for (int i = 0; i < 8; ++i) if (out_id[i]) non_zero = true;
                if (non_zero) return true;
            }
        } else if (f) {
            fclose(f);
        }
    }

    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0 || read(fd, out_id, 8) != 8) {
        if (fd >= 0) close(fd);
        uint32_t t = (uint32_t)time(NULL) ^ 0x52484f44u;
        for (int i = 0; i < 8; ++i) out_id[i] = (uint8_t)((t >> ((i & 3) * 8)) ^ (i * 37 + 13));
    } else {
        close(fd);
    }
    if (!out_id[0] && !out_id[1]) out_id[0] = 0x52;

    FILE *f = fopen(path, "w");
    if (f) {
        for (int i = 0; i < 8; ++i) fprintf(f, "%02x", out_id[i]);
        fputc('\n', f);
        fclose(f);
    }
    return true;
}

static bool upload_card_to_bmc(const uint8_t *frame, size_t flen)
{
    char cmd[200], reply[1024];
    for (size_t off = 0; off < flen; ) {
        size_t chunk = (flen - off) > 108u ? 108u : (flen - off);
        char b64[160];
        if (!b64_encode(frame + off, chunk, b64, sizeof(b64))) return false;
        snprintf(cmd, sizeof(cmd), "ble-pass-put %zu b64:%s", off, b64);
        if (!sp_ble_exchange(cmd, reply, sizeof(reply))) return false;
        off += chunk;
    }
    snprintf(cmd, sizeof(cmd), "ble-pass-commit %zu", flen);
    return sp_ble_exchange(cmd, reply, sizeof(reply));
}

void streetpass_set_badge(streetpass_card_t *card, unsigned style)
{
    card->icon_kind = 1;
    build_preset_emblem(style, card->palette, card->pixels);
}

int streetpass_badge_index(const streetpass_card_t *card)
{
    if (!card->icon_kind) return preset_index(card->preset_id);
    for (int i = 0; i < streetpass_preset_count(); ++i) {
        if (!memcmp(sp_badges[i].palette, card->palette, sizeof(card->palette)) &&
            !memcmp(sp_badges[i].pixels, card->pixels, sizeof(card->pixels))) return i;
    }
    return -1;
}

void streetpass_new_card(streetpass_card_t *card)
{
    memset(card, 0, sizeof(*card));
    bmc_ble_name_info_t info;
    if (bmc_ble_get_name(&info))
        sanitize_utf8(info.alias[0] ? info.alias : info.default_name, sizeof(card->name) - 1, card->name);
    if (!card->name[0]) strcpy(card->name, "罗德岛博士");
    streetpass_set_badge(card, 0);
}

bool streetpass_save_card(const streetpass_card_t *card, bool rotate_id)
{
    if (!card || !card->name[strspn(card->name, " ")] ||
        strlen(card->bio) > streetpass_bio_limit(card)) return false;
    uint8_t pid[8];
    if (card->peer_id[0] && !rotate_id) {
        if (!hex_to_bytes(card->peer_id, pid, sizeof(pid))) return false;
    } else if (!load_or_generate_peer_id(pid, rotate_id)) return false;
    uint8_t frame[480];
    size_t flen = pack_card_frame(pid, card, frame);
    if (!flen || !upload_card_to_bmc(frame, flen)) return false;

    streetpass_card_t saved;
    uint8_t saved_id[8];
    if (!streetpass_get_own_card(&saved) || !hex_to_bytes(saved.peer_id, saved_id, sizeof(saved_id)) ||
        memcmp(pid, saved_id, sizeof(pid)) || strcmp(saved.name, card->name) ||
        strcmp(saved.bio, card->bio) || saved.icon_kind != card->icon_kind) return false;
    if (!card->icon_kind) return saved.preset_id == card->preset_id;
    return !memcmp(saved.palette, card->palette, sizeof(saved.palette)) &&
           !memcmp(saved.pixels, card->pixels, sizeof(saved.pixels));
}

bool streetpass_delete_peer(const char *peer_id, bool also_block)
{
    if (!peer_id || strlen(peer_id) != 16) return false;
    if (also_block) {
        char cmd[64], reply[1024];
        snprintf(cmd, sizeof(cmd), "ble-pass-block %s", peer_id);
        (void)sp_ble_exchange(cmd, reply, sizeof(reply));
    }

    streetpass_card_t *cards = calloc(STREETPASS_MAX_INBOX, sizeof(*cards));
    if (!cards) return false;
    int dir = pass_lock_store(SP_STORE_DIR);
    if (dir < 0) { free(cards); return false; }
    int total = read_inbox(cards, true);
    int out_n = 0;
    for (int i = 0; i < total; ++i) {
        if (strcmp(cards[i].peer_id, peer_id) != 0)
            cards[out_n++] = cards[i];
    }
    bool ok = total >= 0 && save_inbox_cards(cards, out_n, dir);
    close(dir);
    free(cards);
    return ok;
}

bool streetpass_clear_inbox(void)
{
    char reply[1024];
    (void)sp_ble_exchange("ble-pass-clear", reply, sizeof(reply));
    unlink(SP_STORE_DIR "/inbox.jsonl");
    unlink(SP_STORE_DIR "/rejected.jsonl");
    unlink(SP_STORE_DIR "/rejected.jsonl.tmp");
    return true;
}

void streetpass_factory_reset(void)
{
    char reply[1024];
    (void)sp_ble_exchange("ble-pass-reset", reply, sizeof(reply));
    unlink(SP_STORE_DIR "/inbox.jsonl");
    unlink(SP_STORE_DIR "/rejected.jsonl");
    unlink(SP_STORE_DIR "/rejected.jsonl.tmp");
    unlink(SP_STORE_DIR "/peer_id");
    unlink(BADGE_LIBRARY_FILE);
    unlink(BADGE_LIBRARY_FILE ".tmp");
}

static void rgb565_to_bgra(uint16_t c, uint8_t out[4])
{
    uint8_t r5 = (uint8_t)((c >> 11) & 0x1fu);
    uint8_t g6 = (uint8_t)((c >> 5) & 0x3fu);
    uint8_t b5 = (uint8_t)(c & 0x1fu);
    out[0] = b5 * 255 / 31;
    out[1] = g6 * 255 / 63;
    out[2] = r5 * 255 / 31;
    out[3] = 0xffu;                            /* A */
}

void streetpass_render_argb(const streetpass_card_t *card, uint8_t *argb_buf, int size_px)
{
    if (!argb_buf || size_px <= 0) return;
    uint16_t pal[4];
    uint8_t px[256];
    if (card && (card->icon_kind == 1 || card->palette[1] || card->palette[2] || card->palette[3])) {
        memcpy(pal, card->palette, sizeof(pal));
        memcpy(px, card->pixels, sizeof(px));
    } else {
        build_preset_emblem(card ? card->preset_id : 0, pal, px);
    }

    uint8_t bgra[4][4];
    for (int i = 0; i < 4; ++i) rgb565_to_bgra(pal[i], bgra[i]);

    for (int y = 0; y < size_px; ++y) {
        int sy = (y * 32) / size_px;
        if (sy > 31) sy = 31;
        for (int x = 0; x < size_px; ++x) {
            int sx = (x * 32) / size_px;
            if (sx > 31) sx = 31;
            uint8_t byte = px[(sy * 32 + sx) >> 2];
            unsigned idx = (byte >> ((3 - (sx & 3)) * 2)) & 3u;
            memcpy(argb_buf + (y * size_px + x) * 4, bgra[idx], 4);
        }
    }
}
