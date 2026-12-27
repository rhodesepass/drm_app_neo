#pragma once
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef BG_HANDOFF_DIR
#define BG_HANDOFF_DIR "/run"
#endif

/* 主程序重启后已不是该进程的父进程。PID 和进程组号都可能复用。 */
static unsigned long long bg_identity(int pid, const char *executable)
{
    if (pid <= 1 || getpgid(pid) != pid) return 0;
    char path[64], buf[1024];
    struct stat actual, expected;
    snprintf(path,sizeof(path),"/proc/%d/exe",pid);
    if (stat(path,&actual) || stat(executable,&expected) ||
        actual.st_dev != expected.st_dev || actual.st_ino != expected.st_ino) return 0;
    snprintf(path,sizeof(path),"/proc/%d/stat",pid);
    FILE *f = fopen(path,"re");
    if (!f) return 0;
    char *end = fgets(buf,sizeof(buf),f) ? strrchr(buf,')') : NULL;
    fclose(f);
    if (!end) return 0;
    for (int field=3; field<=22; ++field) {
        end = strchr(end,' ');
        if (!end) return 0;
        ++end;
    }
    return strtoull(end,NULL,10);
}

static bool bg_save(const char *uuid, const char *executable, int pid)
{
    unsigned long long start = bg_identity(pid,executable);
    if (!start) return false;
    char path[96], temp[] = BG_HANDOFF_DIR "/epass-bg.XXXXXX";
    snprintf(path,sizeof(path),BG_HANDOFF_DIR "/epass-bg-%s",uuid);
    int fd = mkstemp(temp);
    if (fd < 0) return false;
    bool ok = dprintf(fd,"%d %llu\n",pid,start)>0;
    if (close(fd) || !ok || rename(temp,path)) { unlink(temp); return false; }
    return true;
}

static int bg_restore(const char *uuid, const char *executable)
{
    char path[96];
    snprintf(path,sizeof(path),BG_HANDOFF_DIR "/epass-bg-%s",uuid);
    FILE *f = fopen(path,"re");
    if (!f) return -1;
    int pid;
    unsigned long long start;
    bool ok = fscanf(f,"%d %llu",&pid,&start)==2 && start && bg_identity(pid,executable)==start;
    fclose(f);
    unlink(path);
    return ok ? pid : -1;
}
