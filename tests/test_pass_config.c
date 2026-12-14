#include <assert.h>
#include "../src/prts/operators.c"

static void check_type(const char *type, const char *description, const char *label, opinfo_type_t want){
    prts_operator_entry_t entry;
    prts_t prts = {0};
    cJSON *doc = cJSON_CreateObject();
    cJSON_AddNumberToObject(doc, "version", 2);
    cJSON_AddStringToObject(doc, "uuid", "3a3aa11d-f8d7-4b2d-a84f-000000000001");
    cJSON_AddStringToObject(doc, "name", "TEST");
    cJSON_AddStringToObject(doc, "description", description);
    cJSON_AddStringToObject(cJSON_AddObjectToObject(doc, "loop"), "file", "loop.mp4");
    cJSON *overlay = cJSON_AddObjectToObject(doc, "overlay");
    cJSON_AddStringToObject(overlay, "type", type);
    cJSON *options = cJSON_AddObjectToObject(overlay, "options");
    cJSON_AddNumberToObject(options, "appear_time", 530000);
    if(!label) cJSON_AddBoolToObject(options, "opaque_panel", true);
    if(!strcmp(type, "image")) cJSON_AddNumberToObject(options, "duration", 500000);
    if(!strcmp(type, "bluearchive") && label){
        cJSON_AddStringToObject(options, "english_name", "ASUMA TOKI ");
        cJSON_AddStringToObject(options, "club", "  ゲーム開発部 ");
        cJSON_AddStringToObject(options, "school_logo", "badges/school.png");
        cJSON_AddStringToObject(options, "club_logo", "../outside.png");
        cJSON_AddStringToObject(options, "logo", "/root/res/logo.png");
    }else{
        cJSON_AddStringToObject(options, "image", "overlay.png");
    }
    if(label) cJSON_AddStringToObject(options, "top_left_rhodes", label);
    assert(!operator_from_config(&prts, &entry, "assets/demo", PRTS_SOURCE_NAND, 0, doc));
    assert(entry.opinfo_params.type == want);
    assert(entry.opinfo_params.opaque_panel == (want == OPINFO_TYPE_ENDFIELD && !label));
    assert(entry.opinfo_params.appear_time == (want == OPINFO_TYPE_NONE ? 0 : 530000));
    if(want == OPINFO_TYPE_BLUEARCHIVE){
        const olopinfo_params_t *p = &entry.opinfo_params;
        if(label){
            assert(p->academy && !strcmp(p->academy->given_name, "TEST"));
            assert(!strcmp(p->academy->short_name, "TOKI"));
            assert(!strcmp(p->academy->club, "ゲーム開発部"));
            assert(p->element_count == ACADEMY_LOGO_COUNT);
            assert(!strcmp(p->elements[ACADEMY_SCHOOL_LOGO].image_path, "assets/demo/badges/school.png"));
            assert(!p->elements[ACADEMY_CLUB_LOGO].image_path[0] && !p->elements[ACADEMY_LOGO].image_path[0]);
        }else assert(!p->academy && p->element_count == 1);
    }
    if(want == OPINFO_TYPE_ENDFIELD) assert(!strcmp(entry.opinfo_params.operator_code, "TEST"));
    if(want >= OPINFO_TYPE_BANGDREAM){
        const olopinfo_params_t *p = &entry.opinfo_params;
        assert(p->profile && !strcmp(p->profile->name, "TEST"));
        assert(!p->elements && !p->academy);
        prts_operator_entry_free(&entry);
        cJSON_AddStringToObject(options,"name","  风铃 ");
        cJSON_AddStringToObject(options,"alias","CHIME");
        cJSON_AddStringToObject(options,"group","GROUP");
        cJSON_AddStringToObject(options,"role","ROLE");
        cJSON_AddStringToObject(options,"code","No. 13");
        cJSON_AddStringToObject(options,"tag","TAG");
        cJSON_AddStringToObject(options,"quote","台词");
        cJSON_AddStringToObject(options,"detail","详情");
        cJSON_AddNumberToObject(options,"rating",5);
        cJSON_AddStringToObject(options,"color","#58A0F3");
        cJSON_AddStringToObject(options,"icon","art/mark.png");
        cJSON_AddStringToObject(options,"logo","../shared.png");
        assert(!operator_from_config(&prts,&entry,"assets/demo",PRTS_SOURCE_NAND,0,doc));
        const pass_profile_t *a = p->profile;
        assert(a && !strcmp(a->name,"风铃") && !strcmp(a->alias,"CHIME"));
        assert(!strcmp(a->group,"GROUP") && !strcmp(a->role,"ROLE"));
        assert(!strcmp(a->code,"No. 13") && !strcmp(a->tag,"TAG"));
        assert(!strcmp(a->quote,"台词") && !strcmp(a->detail,"详情"));
        assert(a->rating == 5 && p->color == 0xff58a0f3);
        assert(p->element_count == PASS_IMAGE_COUNT);
        assert(!strcmp(p->elements[PASS_ICON].image_path,"assets/demo/art/mark.png"));
        assert(!p->elements[PASS_LOGO].image_path[0]);
    }
    prts_operator_entry_free(&entry);
    cJSON_Delete(doc);
}

void check_pass_config(void){
    check_type("image", "Blue Archive.", NULL, OPINFO_TYPE_BLUEARCHIVE);
    check_type("image", "Blue Archive - demo", NULL, OPINFO_TYPE_BLUEARCHIVE);
    check_type("image", "Not Blue Archive.", NULL, OPINFO_TYPE_IMAGE);
    check_type("bluearchive", "", NULL, OPINFO_TYPE_BLUEARCHIVE);
    check_type("bluearchive", "", "profile", OPINFO_TYPE_BLUEARCHIVE);
    check_type("endfield", "", NULL, OPINFO_TYPE_ENDFIELD);
    check_type("bangdream", "", NULL, OPINFO_TYPE_BANGDREAM);
    check_type("starrail", "", NULL, OPINFO_TYPE_STARRAIL);
    check_type("manosaba", "", NULL, OPINFO_TYPE_MANOSABA);
    check_type("genshin", "", NULL, OPINFO_TYPE_GENSHIN);
    check_type("zzz", "", NULL, OPINFO_TYPE_ZZZ);
    check_type("wuwa", "", NULL, OPINFO_TYPE_WUWA);
    check_type("danganronpa_v3", "", NULL, OPINFO_TYPE_DANGANRONPA);
    check_type("arknights", "", "ENDFIELD TALOS-II ", OPINFO_TYPE_ENDFIELD);
    check_type("arknights", "", "ENDFILED TALOS-II", OPINFO_TYPE_ENDFIELD);
    check_type("arknights", "Blue Archive.", "ENDFIELD TALOS-III", OPINFO_TYPE_ARKNIGHTS);
    check_type("none", "Blue Archive.", NULL, OPINFO_TYPE_NONE);
}
