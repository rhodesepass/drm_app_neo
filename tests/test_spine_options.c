#include <assert.h>
#include "../src/prts/operators.c"

static olopinfo_params_t parse(const char *text, bool valid)
{
    cJSON *options = cJSON_Parse(text);
    assert(options);
    prts_t prts = {0};
    olopinfo_params_t params = {0};
    int result = parse_spine_options(&prts, "/assets/test", options, &params);
    cJSON_Delete(options);
    assert((result == 0) == valid);
    return params;
}

int main(void)
{
    olopinfo_params_t p = parse("{\"asset\":\"model.spc8\"}", true);
    assert(!p.spine_behavior && !p.spine_animation[0] && p.spine_loop);
    p = parse("{\"asset\":\"model.spc8\",\"behavior\":\"arknights\"}", true);
    assert(p.spine_behavior && !strcmp(p.spine_animation, "Idle"));
    assert(!strcmp(p.spine_start_animation, "Start") && !strcmp(p.spine_interact_animation, "Interact"));
    assert(!strcmp(p.spine_special_animation, "Special") && p.spine_special_cooldown == 30);
    assert(p.spine_special_probability == 0.25f);
    p = parse("{\"asset\":\"model.spc8\",\"behavior\":\"arknights\",\"animation\":\"rest\","
              "\"start_animation\":\"\",\"interact_animation\":\"tap\",\"special_animation\":\"\","
              "\"special_cooldown\":0,\"special_probability\":1,\"x\":-8192,\"y\":8192}", true);
    assert(!strcmp(p.spine_animation, "rest") && !p.spine_start_animation[0]);
    assert(!strcmp(p.spine_interact_animation, "tap") && !p.spine_special_animation[0]);
    assert(p.spine_special_cooldown == 0 && p.spine_special_probability == 1);
    const char *invalid[] = {
        "[]", "null", "{}", "{\"asset\":2}", "{\"asset\":\"\"}",
        "{\"asset\":\"m\",\"behavior\":true}", "{\"asset\":\"m\",\"behavior\":\"unknown\"}",
        "{\"asset\":\"m\",\"special_cooldown\":3}", "{\"asset\":\"m\",\"start_animation\":\"Start\"}",
        "{\"asset\":\"m\",\"animation\":1}", "{\"asset\":\"m\",\"loop\":0}",
        "{\"asset\":\"m\",\"x\":\"1\"}", "{\"asset\":\"m\",\"x\":1.5}", "{\"asset\":\"m\",\"y\":8193}",
        "{\"asset\":\"m\",\"speed\":0}", "{\"asset\":\"m\",\"scale\":1e309}",
        "{\"asset\":\"m\",\"duration\":2147483648}",
        "{\"asset\":\"m\",\"behavior\":\"arknights\",\"animation\":\"\"}",
        "{\"asset\":\"m\",\"behavior\":\"arknights\",\"interact_animation\":false}",
        "{\"asset\":\"m\",\"behavior\":\"arknights\",\"special_cooldown\":3601}",
        "{\"asset\":\"m\",\"behavior\":\"arknights\",\"special_probability\":-0.01}",
        "{\"asset\":\"m\",\"behavior\":\"arknights\",\"special_probability\":1.01}",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) parse(invalid[i], false);
    char long_name[129];
    memset(long_name, 'x', sizeof(long_name) - 1);
    long_name[128] = 0;
    cJSON *options = cJSON_Parse("{\"asset\":\"m\",\"behavior\":\"arknights\"}");
    cJSON_AddStringToObject(options, "special_animation", long_name);
    prts_t prts = {0};
    assert(parse_spine_options(&prts, "/assets/test", options, &p) == -1);
    cJSON_DeleteItemFromObject(options, "special_animation");
    cJSON_AddNumberToObject(options, "special_probability", NAN);
    assert(parse_spine_options(&prts, "/assets/test", options, &p) == -1);
    cJSON_Delete(options);
    puts("PASS: Spine legacy defaults, behavior defaults, custom names, optional disable, strict invalid configuration rejection");
    return 0;
}
