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
static pass_scan_t scan;
void check_pass_config(void);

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
    for(int ms = 0; ms < PASS_END_MS; ms += 33){
        scan.elapsed_us = ms * 1000u;
        pass_draw(&scan, prev);
        memcpy(saved, pixels, sizeof(saved));
        memset(pixels, 0xa7, sizeof(pixels));
        assert(apply_opinfo_palette(scan.params));
        pass_draw(&scan, -1);
        assert(!memcmp(saved, pixels, sizeof(saved)));
        prev = ms;
    }
    scan.elapsed_us = OPINFO_PASS_DURATION_US;
    pass_draw(&scan,prev);
    if(!scan.card.art.vaddr) return;
    assert(!memcmp(pixels,scan.card.art.vaddr,sizeof(pixels)));

    // 覆盖时钟跳变、跨周期、数十天运行和菜单交还，检查局部重绘没有留下上一帧。
    const uint64_t times[] = {66,250,700,1310,2110,3900,5530,7920,8950,11999,15000,
                              28500,57500,119934,120000,UINT64_C(5000000117)};
    unsigned changed = 0;
    for(size_t i=0; i<sizeof(times)/sizeof(times[0]); ++i){
        scan.elapsed_us = OPINFO_PASS_DURATION_US + times[i]*1000u;
        pass_draw(&scan,PASS_END_MS);
        if(memcmp(pixels,scan.card.art.vaddr,sizeof(pixels))) ++changed;
        if(times[i] == 120000) assert(!memcmp(pixels,scan.card.art.vaddr,sizeof(pixels)));
        for(int y=S(160); y<S(450); ++y){
            size_t at = y*OVERLAY_WIDTH + S(30);
            assert(!memcmp(pixels+at, (const uint8_t *)scan.card.art.vaddr+at, S(300)));
        }
        memcpy(saved,pixels,sizeof(saved));
        memset(pixels,0xa7,sizeof(pixels));
        assert(apply_opinfo_palette(scan.params));
        pass_draw(&scan,-1);
        if(memcmp(saved,pixels,sizeof(saved)))
            fprintf(stderr,"展示态恢复不同 type=%d time=%llu\n",scan.card.type,(unsigned long long)times[i]);
        assert(!memcmp(saved,pixels,sizeof(saved)));
        pass_draw_exit(&scan,0);
        assert(!memcmp(saved,pixels,sizeof(saved)));
    }
    assert(changed >= 3);
    scan.elapsed_us = OPINFO_PASS_DURATION_US;
    pass_draw(&scan,PASS_END_MS);
}

static uint8_t pixel(int x, int y){
    return pixels[y * OVERLAY_WIDTH + x];
}

static void check_exit(void){
    const int starts[] = {0, 475, 850, 1600, 3000};
    for(size_t n = 0; n < sizeof(starts) / sizeof(starts[0]); n++){
        scan.params = &params;
        scan.elapsed_us = starts[n] * 1000u;
        pass_draw(&scan, -1);
        memcpy(saved, pixels, sizeof(saved));
        scan.params = NULL;
        pass_draw_exit(&scan, 0);
        assert(!memcmp(saved, pixels, sizeof(saved)));
        pass_draw_exit(&scan, 185);
        if(starts[n] == 3000){
            assert(pixel(ARK_X, OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y) == C8PAL_IDX_WHITE);
            assert(!pixel(OVERLAY_WIDTH - S(15), OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y));
            assert(!pixel(OVERLAY_WIDTH - 1, OVERLAY_HEIGHT - 1));
        }
        pass_draw_exit(&scan, 355);
        assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y));
        if(starts[n] == 3000) assert(pixel(0, 0));
        pass_draw_exit(&scan, UI_LAYER_ANIMATION_DURATION / 1000);
        for(size_t i = 0; i < sizeof(pixels); i++) assert(!pixels[i]);
    }
}

static void check_card(opinfo_type_t type){
    static uint32_t sheet[OVERLAY_WIDTH * OVERLAY_HEIGHT];
    olopinfo_element_t image = {.image_addr = sheet, .image_w = OVERLAY_WIDTH, .image_h = OVERLAY_HEIGHT};
    memset(sheet, 0, sizeof(sheet));
    for(int i = 0; i < OVERLAY_WIDTH * OVERLAY_HEIGHT; i += 17)
        sheet[i] = 0xffffffff;
    olopinfo_params_t options = params;
    options.type = type;
    options.c8_pool_n = 0;
    options.elements = &image;
    options.element_count = 1;
    pass_card_palette(&options);
    assert(apply_opinfo_palette(&options));
    memset(&scan, 0, sizeof(scan));
    scan.overlay = &overlay;
    scan.params = &options;
    assert(pass_card_prepare(&scan.card, &options));
    compare_restored_frames();
    assert(!memcmp(pixels, scan.card.art.vaddr, sizeof(pixels)));
    if(type == OPINFO_TYPE_BLUEARCHIVE){
        for(int i = 0; i < OVERLAY_WIDTH * OVERLAY_HEIGHT; ++i)
            assert(pixels[i] == (sheet[i] ? C8PAL_IDX_WHITE : C8PAL_IDX_TRANSPARENT));
    }else{
        assert(pixel(S(17), S(482)));
        assert(!pixel(S(180), S(320)));
    }
    const int starts[] = {470, 1280, 2175, 3000, 4870};
    for(size_t i = 0; i < sizeof(starts)/sizeof(*starts); ++i){
        scan.elapsed_us = starts[i]*1000u;
        pass_draw(&scan, -1);
        memcpy(saved, pixels, sizeof(saved));
        scan.params = NULL;
        pass_draw_exit(&scan, 0);
        assert(!memcmp(saved, pixels, sizeof(saved)));
        pass_draw_exit(&scan, 270);
        assert(memcmp(saved, pixels, sizeof(saved)));
        pass_draw_exit(&scan, 500);
        for(size_t j = 0; j < sizeof(pixels); ++j) assert(!pixels[j]);
    }
    pass_card_release(&scan.card);
    if(type == OPINFO_TYPE_ENDFIELD){
        options.opaque_panel = true;
        assert(pass_card_prepare(&scan.card, &options));
        const uint8_t *art = (const uint8_t *)scan.card.art.vaddr;
        for(int y = S(480); y < S(635); ++y)
            assert(c8pal_color(art[y * OVERLAY_WIDTH + S(4)]) == 0xff000000u);
        pass_card_release(&scan.card);
    }
}

static bool has_pixels(int left, int top, int right, int bottom){
    for(int y = S(top); y < S(bottom); ++y)
        for(int x = S(left); x < S(right); ++x)
            if(pixel(x,y)) return true;
    return false;
}

static void check_text_blending(void){
    enum { W = S(92), H = S(28) };
    static uint32_t mask[W * H];
    static uint8_t actual[W * H], expected[W * H];
    const lv_font_t *font = font_get(FONT_BODY, 14);
    fbdraw_rect_t clip = {-S(4),-S(2),S(83),S(27)};
    fbdraw_fb_t rgba = {mask,W,H,FBDRAW_FMT_ARGB8888};
    fbdraw_fb_t got = {(uint32_t *)actual,W,H,FBDRAW_FMT_C8};
    fbdraw_fb_t ref = {(uint32_t *)expected,W,H,FBDRAW_FMT_C8};
    const char *text = "AV 字 123456\n明日 TEST";
    fbdraw_text(&rgba,&clip,text,font,0xffffffff,0,0);
    for(int alpha=127; alpha<=255; alpha+=128){
        // 逐行与逐字的遍历顺序不同，固定 RGB555 每个灰阶桶的首个命中色。
        assert(c8pal_commit());
        for(unsigned g=0; g<256; g+=8) c8pal_index(0xff000000u | g*0x10101u);
        int ink = 0;
        for(int i=0; i<W*H; ++i){
            actual[i] = expected[i] = i%3 == 0 ? C8PAL_IDX_WHITE : i%3 == 1 ? C8PAL_IDX_BLACK : 0;
            int x = i%W, y = i/W;
            int a = ((mask[i] >> 24)*alpha+127)/255;
            if(!a) continue;
            assert(x < clip.x+clip.w && y < clip.y+clip.h);
            fbdraw_blend_px(&ref,x,y,255,255,255,a);
            ++ink;
        }
        assert(ink > 0);
        fbdraw_text(&got,&clip,text,font,((uint32_t)alpha<<24)|0xffffff,0,0);
        assert(!memcmp(actual,expected,sizeof(actual)));
    }
}

static void check_student(void){
    static uint8_t no_logo[OVERLAY_BUF_BYTES];
    const lv_font_t *body = font_get(FONT_BODY, 14);
    const char *required = "飛鳥馬トキあすま開発部対策委員会髙﨑凜眞櫻澤";
    uint32_t pos = 0;
    while(required[pos]){
        lv_font_glyph_dsc_t glyph;
        uint32_t cp = lv_text_encoded_next(required, &pos);
        assert(lv_font_get_glyph_dsc(body, &glyph, cp, 0) && !glyph.is_placeholder);
    }
    academy_profile_t student = {
        .family_reading = "しらいし", .family_name = "白石", .given_name = "凜",
        .english_name = "A VERY LONG STUDENT NAME ON THE RIGHT EDGE",
        .short_name = "RIN", .club = "ゲーム開発部", .school = "北星学園",
        .birthday = "03.07", .cv = "甲\U0010ffff乙"
    };
    olopinfo_params_t opt = {.type = OPINFO_TYPE_BLUEARCHIVE, .academy = &student, .color = 0xff72b3fc};
    pass_card_palette(&opt);
    assert(apply_opinfo_palette(&opt));
    memset(&scan, 0, sizeof(scan));
    scan.overlay = &overlay;
    scan.params = &opt;
    assert(pass_card_prepare(&scan.card, &opt));
    compare_restored_frames();
    assert(has_pixels(0,0,190,264) && has_pixels(312,0,360,508));
    assert(has_pixels(0,508,218,640) && !has_pixels(218,508,360,640));
    assert(!has_pixels(190,0,312,508) && !has_pixels(0,264,190,508));
    memcpy(no_logo, pixels, sizeof(no_logo));
    pass_card_release(&scan.card);
    strcpy(student.cv,"甲·乙");
    assert(pass_card_prepare(&scan.card, &opt));
    assert(!memcmp(scan.card.art.vaddr,no_logo,sizeof(no_logo)));
    pass_card_release(&scan.card);

    // 以纯色块代替徽标，确认像素只取自当前包。
    uint32_t square = 0xffffffff;
    olopinfo_element_t badges[ACADEMY_LOGO_COUNT] = {0};
    for(int i = 0; i < ACADEMY_LOGO_COUNT; i++){
        badges[i].image_addr = &square;
        badges[i].image_w = badges[i].image_h = 1;
    }
    opt.elements = badges;
    opt.element_count = ACADEMY_LOGO_COUNT;
    assert(pass_card_prepare(&scan.card, &opt));
    compare_restored_frames();
    assert(pixel(S(48),S(600)) == C8PAL_IDX_WHITE);
    assert(pixel(S(150),S(600)) == C8PAL_IDX_WHITE);
    assert(pixel(S(290),S(600)) == C8PAL_IDX_WHITE);
    pass_card_release(&scan.card);
    memset(badges,0,sizeof(badges));
    assert(pass_card_prepare(&scan.card, &opt));
    assert(!memcmp(scan.card.art.vaddr,no_logo,sizeof(no_logo)));
    pass_card_release(&scan.card);
}

static void check_design(opinfo_type_t type, bool full){
    const pass_design_t *design = pass_design_for(type);
    assert(design && design->color_count <= 32);
    pass_profile_t profile = {.name="南风"};
    static uint32_t square[] = {0xff58a0f3, 0xffffffff, 0xff58a0f3, 0xffffffff};
    olopinfo_element_t images[PASS_IMAGE_COUNT] = {0};
    olopinfo_params_t opt = {.type=type,.profile=&profile};
    if(full){
        strcpy(profile.name,"这是一个特别长的跨语言测试姓名 テスト ABCDEFG");
        strcpy(profile.group,"ARCHIVE / 测试部门");
        strcpy(profile.role,"角色与职务");
        strcpy(profile.alias,"LONG ENGLISH ALIAS");
        strcpy(profile.tag,"TEST");
        strcpy(profile.code,"ID 03");
        strcpy(profile.quote,"断帧和恢复时要保留文字。");
        strcpy(profile.detail,"缺字 \U0010ffff 和特殊字符。");
        profile.rating = 5;
        opt.color = 0xff58a0f3;
        opt.elements = images;
        opt.element_count = PASS_IMAGE_COUNT;
        for(int i = 0; i < PASS_IMAGE_COUNT; i++){
            images[i].image_addr = square;
            images[i].image_w = images[i].image_h = 2;
        }
    }
    pass_card_palette(&opt);
    assert(apply_opinfo_palette(&opt));
    memset(&scan,0,sizeof(scan));
    scan.overlay = &overlay;
    scan.params = &opt;
    assert(pass_card_prepare(&scan.card,&opt));
    assert(scan.card.design == design);
    assert(scan.card.accent == (full ? opt.color : design->accent));
    compare_restored_frames();
    assert(!memcmp(pixels,scan.card.art.vaddr,sizeof(pixels)));
    assert(has_pixels(0,460,360,640));
    assert(!has_pixels(30,160,330,450));
    if(full) assert(memchr(pixels,c8pal_find_exact(opt.color),sizeof(pixels)));
    scan.params = NULL;
    const int stops[] = {380, 870, 1600, 2420, 3000, 6100};
    for(size_t i=0; i<sizeof(stops)/sizeof(*stops); ++i){
        scan.elapsed_us = stops[i]*1000u;
        pass_draw(&scan,-1);
        memcpy(saved,pixels,sizeof(saved));
        pass_draw_exit(&scan,0);
        if(memcmp(saved,pixels,sizeof(saved)))
            fprintf(stderr,"退场首帧不同 type=%d time=%d full=%d\n",type,stops[i],full);
        assert(!memcmp(saved,pixels,sizeof(saved)));
        for(int ms=25; ms<=500; ms+=25){
            pass_draw_exit(&scan,ms);
            if(ms==275 && stops[i]==3000) assert(memcmp(saved,pixels,sizeof(saved)));
        }
        assert(!has_pixels(0,0,360,640));
    }
    pass_card_release(&scan.card);
}

int main(void){
    lv_init();
    log_set_level_c(LOG_ERROR);
    assert(!font_registry_init());
    c8pal_init(NULL);
    check_pass_config();
    check_text_blending();
    load_assets();
    c8pal_pool_add_ramp(params.c8_pool, &params.c8_pool_n, C8PAL_DYN_QUOTA,
                        0xff000000 | params.color, C8PAL_THEME_RAMP_LEVELS);
    memset(icon, 0xff, sizeof(icon));
    for(size_t i = 0; i < sizeof(logo) / sizeof(logo[0]); i++)
        logo[i] = (uint32_t)(128 + i % 128) << 24 | 0xffffff;
    prepare();
    compare_restored_frames();

    scan.elapsed_us = 0;
    pass_draw(&scan, -1);
    assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y));
    assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y));
    scan.elapsed_us = 1600000;
    pass_draw(&scan, 0);
    assert(pixel(ARK_X + S(25), OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y) == C8PAL_IDX_WHITE);
    assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y + S(45)));
    assert(pixel(ARK_X + OVERLAY_ARKNIGHTS_LINE_WIDTH - 1, OVERLAY_ARKNIGHTS_UPPERLINE_OFFSET_Y) == C8PAL_IDX_WHITE);
    scan.elapsed_us = 3000000;
    pass_draw(&scan, 1600);
    assert(PASS_END_MS == 3000);
    assert(pixel(ARK_X, OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y + S(45)) == C8PAL_IDX_WHITE);
    memcpy(saved, pixels, sizeof(saved));
    scan.elapsed_us += 500000;
    pass_draw(&scan, 3000);
    assert(memcmp(saved, pixels, sizeof(saved)));
    assert(!memcmp(saved + ARK_Y * OVERLAY_WIDTH, pixels + ARK_Y * OVERLAY_WIDTH,
                   ARK_H * OVERLAY_WIDTH));
    check_exit();
    check_card(OPINFO_TYPE_BLUEARCHIVE);
    check_card(OPINFO_TYPE_ENDFIELD);
    check_student();
    for(int type=OPINFO_TYPE_BANGDREAM; type<=OPINFO_TYPE_DANGANRONPA; ++type){
        check_design(type,false);
        check_design(type,true);
    }

    params.logo_addr = params.class_addr = NULL;
    strcpy(params.top_right_bar_text, "LONGOPERATORNAME123456789012345 TEST");
    strcpy(params.rhodes_text, "FIELD TEST");
    prepare();
    compare_restored_frames();
    assert(!pixel(ARK_X, OVERLAY_ARKNIGHTS_CLASS_ICON_OFFSET_Y));
    font_registry_deinit();
    printf("PASS: %d 十套通行证配置、3 秒入场、跳帧、逐帧重建、可选素材与半途退场\n", OVERLAY_WIDTH);
    return 0;
}
