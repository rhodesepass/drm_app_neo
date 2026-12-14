#include <assert.h>
#include "../src/overlay/opinfo.c"

static uint8_t pixels[OVERLAY_BUF_BYTES], saved[OVERLAY_BUF_BYTES], assets[OVERLAY_BUF_BYTES];
static uint32_t icon[S(50) * S(50)], logo[S(75) * S(35)];
static overlay_t overlay = {.overlay_buf = {.vaddr = pixels}};
static olopinfo_params_t params = {
    .type = OPINFO_TYPE_ARKNIGHTS, .operator_name = "POLARIS", .color = 0xd69832,
    .operator_code = "编号 / A-014", .barcode_text = "A-014", .staff_text = "STAFF",
    .aux_text = "Polar Survey Team / North Station\n12345678901234567890123456789012345\nStation",
    .class_addr = icon, .class_w = S(50), .class_h = S(50),
    .logo_addr = logo, .logo_w = S(75), .logo_h = S(35)
};
static ark_scan_t scan;

int drm_warpper_set_palette(drm_warpper_t *drm, const uint32_t colors[256]){
    return 0;
}

static void load_assets(void){
    static cacheassets_t cache;
    const char *names[] = {"ak_bar", "btm_left_bar", "top_left_rect", "top_left_rhodes",
                           "top_right_bar", "top_right_arrow"};
    cacheassets_init(&cache, assets, sizeof(assets));
    for(int i = 0; i < CACHE_ASSETS_MAX_ASSET_MAX; i++){
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s_%dx.c8", ASSET_DIR, names[i], UI_SCALE);
        cacheassets_put_asset(&cache, i, path);
        assert(cache.asset_addr[i]);
    }
}

static void prepare(void){
    assert(apply_opinfo_palette(&params));
    memset(&scan, 0, sizeof(scan));
    scan.overlay = &overlay;
    scan.params = &params;
    ark_prepare(&scan);
}

static void compare_restored_frames(void){
    int prev = -1;
    for(int ms = 0; ms < 3100; ms += 33){
        scan.elapsed_us = ms * 1000u;
        ark_draw(&scan, prev);
        memcpy(saved, pixels, sizeof(saved));
        memset(pixels, 0xa7, sizeof(pixels));
        assert(apply_opinfo_palette(&params));
        ark_draw(&scan, -1);
        assert(!memcmp(saved, pixels, sizeof(saved)));
        prev = ms;
    }
}

static uint8_t pixel(int x, int y){
    return pixels[y * OVERLAY_WIDTH + x];
}

static void check_exit(void){
    const int starts[] = {0, 475, 850, 1600, 3000};
    for(size_t n = 0; n < sizeof(starts) / sizeof(starts[0]); n++){
        scan.params = &params;
        scan.elapsed_us = starts[n] * 1000u;
        ark_draw(&scan, -1);
        memcpy(saved, pixels, sizeof(saved));
        scan.params = NULL;
        ark_draw_exit(&scan, 0);
        assert(!memcmp(saved, pixels, sizeof(saved)));
        ark_draw_exit(&scan, 185);
        if(starts[n] == 3000){
            assert(pixel(ARK_X, OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y) == C8PAL_IDX_WHITE);
            assert(!pixel(OVERLAY_WIDTH - S(15), OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y));
            assert(!pixel(OVERLAY_WIDTH - 1, OVERLAY_HEIGHT - 1));
        }
        ark_draw_exit(&scan, 355);
        assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y));
        if(starts[n] == 3000) assert(pixel(0, 0));
        ark_draw_exit(&scan, UI_LAYER_ANIMATION_DURATION / 1000);
        for(size_t i = 0; i < sizeof(pixels); i++) assert(!pixels[i]);
    }
}

int main(void){
    lv_init();
    log_set_level_c(LOG_ERROR);
    assert(!font_registry_init());
    c8pal_init(NULL);
    load_assets();
    c8pal_pool_add_ramp(params.c8_pool, &params.c8_pool_n, C8PAL_DYN_QUOTA,
                        0xff000000 | params.color, C8PAL_THEME_RAMP_LEVELS);
    memset(icon, 0xff, sizeof(icon));
    for(size_t i = 0; i < sizeof(logo) / sizeof(logo[0]); i++)
        logo[i] = (uint32_t)(128 + i % 128) << 24 | 0xffffff;
    prepare();
    compare_restored_frames();

    scan.elapsed_us = 0;
    ark_draw(&scan, -1);
    assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y));
    assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y));
    scan.elapsed_us = 1600000;
    ark_draw(&scan, 0);
    assert(pixel(ARK_X + S(25), OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y) == C8PAL_IDX_WHITE);
    assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y + S(45)));
    assert(pixel(ARK_X + OVERLAY_ARKNIGHTS_LINE_WIDTH - 1, OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y) == C8PAL_IDX_WHITE);
    scan.elapsed_us = 3000000;
    ark_draw(&scan, 1600);
    assert(ARK_END_MS == 3000);
    assert(pixel(ARK_X, OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y + S(45)) == C8PAL_IDX_WHITE);
    memcpy(saved, pixels, sizeof(saved));
    scan.elapsed_us += 500000;
    ark_draw(&scan, 3000);
    assert(memcmp(saved, pixels, sizeof(saved)));
    assert(!memcmp(saved + ARK_Y * OVERLAY_WIDTH, pixels + ARK_Y * OVERLAY_WIDTH,
                   ARK_H * OVERLAY_WIDTH));
    check_exit();

    params.logo_addr = params.class_addr = NULL;
    strcpy(params.top_right_bar_text, "LONGOPERATORNAME123456789012345 TEST");
    strcpy(params.rhodes_text, "FIELD TEST");
    prepare();
    compare_restored_frames();
    assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y));
    font_registry_deinit();
    printf("PASS: %d 3 秒扫描入场、跳帧、逐帧重建、可选素材、箭头循环与半途退场\n", OVERLAY_WIDTH);
    return 0;
}
