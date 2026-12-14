#include "screen_packages.h"
#include "screen_common.h"
#include "screen_manager.h"
#include "ui_metrics.h"
#include "ui_screens/handoff.h"
#include "utils/cJSON.h"
#include "utils/misc.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <unistd.h>
#include <sys/wait.h>
#endif

enum { VISIBLE = 6, MAX_ENTRIES = 96 };
typedef struct {
    char name[96], version[40], note[384], arg[256];
    bool install, sd;
} package_entry_t;

static struct {
    lv_obj_t *row[VISIBLE], *name[VISIBLE], *ver[VISIBLE], *note, *count;
    package_entry_t items[MAX_ENTRIES];
    int focus, count_items;
    bool confirm, card;
    uint32_t last_check;
    char job[33], message[160];
    char from[48], target[48], package[64];
} ui;

static cJSON *load(const char *path)
{
    size_t len;
    char *text = read_file_all(path, &len);
    cJSON *obj = text ? cJSON_Parse(text) : NULL;
    free(text);
    return obj;
}

static const char *field(cJSON *obj, const char *key)
{
    const char *value = cJSON_GetStringValue(cJSON_GetObjectItem(obj,key));
    return value ? value : "";
}

static package_entry_t *add(const char *name, const char *ver, const char *note)
{
    package_entry_t *item = &ui.items[ui.count_items++];
    memset(item, 0, sizeof(*item));
    snprintf(item->name,sizeof(item->name),"%s",name);
    snprintf(item->version,sizeof(item->version),"%s",ver);
    snprintf(item->note,sizeof(item->note),"%s",note);
    return item;
}

static void packages_at(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *p;
    while (ui.count_items < MAX_ENTRIES && (p = readdir(d))) {
        size_t n = strlen(p->d_name);
        if (n < 6 || n > 88 || strcmp(p->d_name+n-5, ".eppk") || p->d_name[0]=='.') continue;
        package_entry_t *item = add(p->d_name,"安装","轻触安装，按返回键取消");
        item->install = true;
        snprintf(item->arg,sizeof(item->arg),"%s/%.88s",dir,p->d_name);
    }
    closedir(d);
}

static void reload(void)
{
    ui.count_items = 0;
    add("返回设置","‹","本地安装包放在 /root/packages 或 /sd/packages");
    cJSON *cat = load("/run/epass-packages/catalog.json");
    ui.card = cJSON_GetNumberValue(cJSON_GetObjectItem(cat,"sdMount"))>0;
    cJSON *fw = cJSON_GetObjectItem(cat,"firmware");
    char buf[384];
    snprintf(buf,sizeof(buf),"%.12s",field(fw,"rootfs"));
    add("基础系统",buf,"请通过手机或电脑升级系统固件");
    add("Linux",field(fw,"linux"),"内核与设备树");
    snprintf(buf,sizeof(buf),"%.12s",field(fw,"opensbi"));
    add("OpenSBI",*buf ? buf : "未知","独立启动固件 · SHA-256");
    snprintf(buf,sizeof(buf),"%.12s", field(fw,"bmc_build"));
    add("BMC",buf,field(fw,"bmc_version"));
    snprintf(buf,sizeof(buf),"%.12s",field(fw,"srgnboot_version"));
    add("srgnboot",buf,"随 BMC 升级");
    snprintf(buf,sizeof(buf),"%.0f",cJSON_GetNumberValue(cJSON_GetObjectItem(fw,"touchVersion")));
    add("触控固件",*buf && strcmp(buf,"nan") ? buf : "未知",
        cJSON_IsTrue(cJSON_GetObjectItem(fw,"touchOK")) ? "触控正常，随 BMC 升级" : "触控版本未确认");
    cJSON *r;
    for (int group=0; group<2; ++group) {
        cJSON_ArrayForEach(r,cJSON_GetObjectItem(cat,"items")) {
            bool system = !strcmp(field(r,"scope"),"system");
            if (system != (group==0)) continue;
            if (ui.count_items >= MAX_ENTRIES) break;
            const char *src = field(r,"source"), *state = field(r,"state");
            bool sd = !strcmp(src,"sd"), nand = !strcmp(src,"nand");
            const char *storage = !strcmp(src,"rom") ? "内置" : sd ? "SD 卡" : nand ? "系统盘" :
                                  !strcmp(src,"debug") ? "调试覆盖" : !strcmp(src,"manual-sd") ? "SD 卡 · 手动" : "系统盘 · 手动";
            const char *status = !strcmp(state,"active") ?
                    (cJSON_IsTrue(cJSON_GetObjectItem(r,"running")) ? "运行中" : "已选用") :
                    !strcmp(state,"repair") ? "待修复" : !strcmp(state,"incompatible") ? "不兼容" :
                    !strcmp(state,"conflict") ? "同名冲突" : "未选用";
            snprintf(buf,sizeof(buf),"%s · %s · %s%s\n%s",system?"系统":"应用",storage,status,
                     sd || nand ? "，轻触移除" : "",field(r,"description"));
            const char *version=field(r,"app_ver");
            package_entry_t *item=add(field(r,"name"),*version ? version : field(r,"version"),buf);
            if (sd || nand) {
                item->sd = sd;
                snprintf(item->arg,sizeof(item->arg),"%s",field(r,"id"));
            }
        }
    }
    packages_at("/root/packages");
    if (ui.card) packages_at("/sd/packages");
    cJSON_Delete(cat);
    ui.focus = LV_CLAMP(0,ui.focus,ui.count_items-1);
}

static void render(void)
{
    int top = LV_CLAMP(0,ui.focus-2,LV_MAX(0,ui.count_items-VISIBLE));
    for (int i=0; i<VISIBLE; ++i) {
        int index = i+top;
        lv_obj_set_flag(ui.row[i],LV_OBJ_FLAG_HIDDEN,index >= ui.count_items);
        if (index >= ui.count_items) continue;
        package_entry_t *item=&ui.items[index];
        lv_label_set_text(ui.name[i],item->name);
        lv_label_set_text(ui.ver[i],item->version);
        hf_center_label(ui.name[i],10,22);
        hf_center_label(ui.ver[i],176,22);
        hf_row_selected(ui.row[i],index == ui.focus);
    }
    package_entry_t *item=&ui.items[ui.focus];
    const char *text = item->note;
    if (ui.confirm) text = !item->install ? "再次轻触确认移除，返回取消" :
        item->sd ? "安装到 SD 卡？左右切换，轻触确认" :
        ui.card ? "安装到系统盘？左右切换，轻触确认" : "安装到系统盘？轻触确认";
    if (*ui.message) text=ui.message;
    lv_label_set_text(ui.note,text);
    lv_label_set_text_fmt(ui.count,"%d / %d",ui.focus+1,ui.count_items);
}

static void submit(package_entry_t *item)
{
#if !defined(_WIN32) && !defined(EPASS_PC_TARGET)
    FILE *f=fopen("/proc/sys/kernel/random/uuid","r");
    char uuid[40];
    if (!f || !fgets(uuid,sizeof(uuid),f)) {
        if (f) fclose(f);
        strcpy(ui.message,"无法创建任务");
        return;
    }
    fclose(f);
    unsigned n=0;
    for (int i=0; uuid[i] && n<32; ++i) if (uuid[i]!='-') ui.job[n++]=uuid[i];
    pid_t child=fork();
    if (!child) {
        if (*ui.from) {
            execl("/rom/usr/bin/epass-packages","epass-packages","local",ui.job,
                  item->sd?"sd":"nand","install",item->arg,ui.from,ui.target,ui.package,(char *)NULL);
            _exit(1);
        }
        execl("/rom/usr/bin/epass-packages","epass-packages","local",ui.job,
              item->sd?"sd":"nand",item->install?"install":"remove",item->arg,(char *)NULL);
        _exit(1);
    }
    int status;
    if (child<0 || waitpid(child,&status,0)<0 || status) {
        *ui.job=0;
        strcpy(ui.message,"任务提交失败，请确认存储卡状态");
    } else strcpy(ui.message,"正在校验软件包…");
#else
    (void)item;
    strcpy(ui.message,"请在设备上操作");
#endif
}

bool screen_packages_key(uint32_t key)
{
    if (key==LV_KEY_ESC && ui.confirm) { ui.confirm=false; *ui.from=0; *ui.message=0; }
    else if (key==LV_KEY_ESC || (key==LV_KEY_ENTER && !ui.focus)) {
        screen_show(SCREEN_SETTINGS);
        return true;
    } else if (*ui.job) return true;
    else if (key==LV_KEY_ENTER) {
        *ui.message=0;
        package_entry_t *item=&ui.items[ui.focus];
        if (ui.confirm) { ui.confirm=false; submit(item); *ui.from=0; }
        else if (*item->arg) ui.confirm=true;
    } else if (key==LV_KEY_LEFT || key==LV_KEY_RIGHT) {
        if (*ui.from) return true;
        *ui.message=0;
        package_entry_t *item=&ui.items[ui.focus];
        if (!ui.confirm) ui.focus=LV_CLAMP(0,ui.focus+(key==LV_KEY_RIGHT?1:-1),ui.count_items-1);
        else if (ui.card && item->install) item->sd=!item->sd;
    } else return false;
    render();
    return true;
}

void screen_packages_tick(void)
{
    if (!*ui.job || lv_tick_elaps(ui.last_check)<500) return;
    ui.last_check=lv_tick_get();
    char path[160];
    snprintf(path,sizeof(path),"/overlay/persist/packages/jobs/%s/status.json",ui.job);
    cJSON *r=load(path);
    if (r && cJSON_IsFalse(cJSON_GetObjectItem(r,"pending"))) {
        *ui.job=0;
        if (cJSON_GetNumberValue(cJSON_GetObjectItem(r,"error"))==EALREADY &&
            cJSON_IsTrue(cJSON_GetObjectItem(r,"downgrade")) && ui.items[ui.focus].install) {
            snprintf(ui.from,sizeof(ui.from),"%s",field(r,"currentVersion"));
            snprintf(ui.target,sizeof(ui.target),"%s",field(r,"version"));
            snprintf(ui.package,sizeof(ui.package),"%s",field(r,"package"));
            snprintf(ui.message,sizeof(ui.message),"降级 %s → %s？\n轻触确认，返回取消",ui.from,ui.target);
            ui.confirm=true;
        } else {
            snprintf(ui.message,sizeof(ui.message),"%s",*field(r,"message")?field(r,"message"):"操作已完成");
            reload();
        }
        render();
    }
    cJSON_Delete(r);
}

static void enter(lv_event_t *e)
{
    (void)e;
    lv_group_remove_all_objs(screens_group());
    ui.focus=0;
    *ui.from=0;
    ui.confirm=false;
    if (!*ui.job) *ui.message=0;
    reload();
    render();
}

lv_obj_t *screen_packages_create(void)
{
    lv_obj_t *root=ui_screen_root_bare();
    lv_obj_set_style_bg_opa(root,LV_OPA_TRANSP,0);
    lv_obj_t *panel=hf_panel(root,16,86,328,468,ui_theme_is_dark()?235:245);
    hf_label(panel,16,16,296,UI_FONT_TITLE,"系统与应用更新");
    for (int i=0;i<VISIBLE;i++) {
        ui.row[i]=hf_row(panel,8,62+i*46,310,44);
        ui.name[i]=hf_label(ui.row[i],10,0,164,UI_FONT_BODY,"");
        ui.ver[i]=hf_label(ui.row[i],176,0,122,UI_FONT_UI,"");
        lv_obj_set_height(ui.name[i], S(24));
        lv_obj_set_height(ui.ver[i], S(24));
        lv_label_set_long_mode(ui.name[i],LV_LABEL_LONG_DOT);
        lv_label_set_long_mode(ui.ver[i],LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(ui.ver[i],LV_TEXT_ALIGN_RIGHT,0);
    }
    ui.note=hf_label(panel,16,344,296,UI_FONT_BODY,"");
    lv_obj_set_height(ui.note,S(76));
    lv_label_set_long_mode(ui.note,LV_LABEL_LONG_DOT);
    ui.count=hf_label(panel,16,418,296,UI_FONT_META,"");
    lv_obj_set_style_text_align(ui.count,LV_TEXT_ALIGN_RIGHT,0);
    lv_obj_add_event_cb(root,enter,LV_EVENT_SCREEN_LOAD_START,NULL);
    return root;
}
