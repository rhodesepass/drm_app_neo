#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STREETPASS_MAX_INBOX 64
#ifndef SP_STORE_DIR
#ifdef EPASS_PC_TARGET
#define SP_STORE_DIR "/tmp/epass_pc_streetpass"
#else
#define SP_STORE_DIR "/root/.epass/streetpass"
#endif
#endif

typedef enum {
    SP_MODE_AUTO  = 1,
    SP_MODE_AWAKE = 2,
} streetpass_mode_t;

typedef struct {
    streetpass_mode_t mode;
    bool     configured;
    bool     enabled;
    bool     confirmed;
    char     peer_id[17];
    char     rf[8];
    uint32_t bmc_unread;
    int      inbox_total;
} streetpass_status_t;

typedef struct {
    char     peer_id[17];
    char     name[49];
    char     bio[241];
    uint8_t  icon_kind;      /* 0 = preset_id, 1 = 32x32 4-color */
    uint16_t preset_id;
    uint16_t palette[4];     /* RGB565 */
    uint8_t  pixels[256];    /* 2bpp packed 32x32 */
    uint32_t ts;
    uint32_t count;
    uint32_t unread;
    uint32_t last_seq, last_count;
    uint32_t span_m;
    int      rssi;
    bool     awake;
} streetpass_card_t;

bool streetpass_get_status(streetpass_status_t *out);
bool streetpass_set_enabled(bool enabled, bool confirm);
bool streetpass_set_mode(streetpass_mode_t mode);
bool streetpass_get_own_card(streetpass_card_t *out);
void streetpass_new_card(streetpass_card_t *card);
void streetpass_set_badge(streetpass_card_t *card, unsigned style);
int streetpass_badge_index(const streetpass_card_t *card);
size_t streetpass_bio_limit(const streetpass_card_t *card);
bool streetpass_save_card(const streetpass_card_t *card, bool rotate_id);

/* Fast sysfs check for /sys/class/power_supply/epass-bmc/ble_pass_unread (-1 if absent). */
int streetpass_peek_bmc_unread(void);

/* Drain unread encounters from BMC into persistent /root/.epass/streetpass/inbox.jsonl.
 * Returns number of newly synced batches/records (>= 0), or -1 on error. */
int streetpass_sync_inbox(void);

/* Load saved encounters (newest first) up to max_items. Returns loaded count. */
int streetpass_load_inbox(streetpass_card_t *out, int max_items);
uint32_t streetpass_unread_count(void);
bool streetpass_mark_read(streetpass_card_t *cards, int total, int first, int rows);

bool streetpass_delete_peer(const char *peer_id, bool also_block);
bool streetpass_clear_inbox(void);
void streetpass_factory_reset(void);

/* Render card's 32x32 4-color icon (or built-in preset emblem) into size_px * size_px ARGB8888. */
void streetpass_render_argb(const streetpass_card_t *card, uint8_t *argb_buf, int size_px);

int streetpass_preset_count(void);
const char *streetpass_preset_name(unsigned style_idx);

#ifdef __cplusplus
}
#endif
