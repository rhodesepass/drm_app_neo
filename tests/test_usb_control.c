#include "system/usb_control.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static void reply(int listener, const char *command, const char *response)
{
    int fd = accept(listener, NULL, NULL);
    assert(fd >= 0);
    char buf[32];
    assert(recv(fd, buf, sizeof(buf), 0) == (ssize_t)strlen(command));
    assert(!memcmp(buf, command, strlen(command)));
    if (response) {
        size_t len = strlen(response);
        assert(send(fd, response, len, MSG_NOSIGNAL) == (ssize_t)len);
    } else {
        // 让采样线程先超时，下一次正常查询仍应可用。
        assert(recv(fd, buf, sizeof(buf), 0) == 0);
    }
    close(fd);
}

static void check_poll(void)
{
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
    const char *replies[] = {
        "OK state=ACTIVE func=demo_1 suspended=0 preferred=mtp plugin=1",
        "OK state=HANDOFF func=- suspended=0 preferred=mtp plugin=0",
        "OK func=ble",
        "OK func=ble plugin=",
        "OK func=ble plugin=12",
        "OK func=- plugin=1",
        "ERR",
        "OK",
    };
    char plugin[32];
    assert(usb_control_poll(pair[0], plugin, sizeof(plugin)) == 0);
    for (size_t i = 0; i < sizeof(replies) / sizeof(replies[0]); ++i) {
        size_t len = strlen(replies[i]);
        assert(send(pair[1], replies[i], len, 0) == (ssize_t)len);
        int result = usb_control_poll(pair[0], i < 6 ? plugin : NULL, sizeof(plugin));
        assert(result == (i < 2 || i == 7 ? 1 : -1));
        if (i == 0) assert(!strcmp(plugin, "demo_1"));
        if (i == 1) assert(!*plugin);
    }
    close(pair[1]);
    assert(usb_control_poll(pair[0], plugin, sizeof(plugin)) == -1);
    close(pair[0]);
}

int main(void)
{
    check_poll();
    char dir[] = "/tmp/epass-usb-XXXXXX";
    assert(USB_CONTROL_PATH[0] == '.' && mkdtemp(dir) && !chdir(dir));
    assert(usb_control_ble_status() == 0);
    int listener = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = USB_CONTROL_PATH };
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&addr, sizeof(addr)));
    assert(!listen(listener, 4));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        alarm(5);
        reply(listener, "status", "OK state=ACTIVE func=ble suspended=0 preferred=mtp");
        reply(listener, "status", "OK state=ACTIVE func=mtp suspended=0 preferred=ble");
        reply(listener, "status", "OK func=ble-other");
        reply(listener, "status", "ERR func=ble");
        reply(listener, "status", NULL);
        reply(listener, "status", "OK func=ble");
        reply(listener, "menu", "OK");
        _exit(0);
    }
    close(listener);
    assert(usb_control_ble_status() == 1);
    assert(usb_control_ble_status() == 0);
    assert(usb_control_ble_status() == 0);
    assert(usb_control_ble_status() == -1);
    assert(usb_control_ble_status() == -1);
    assert(usb_control_ble_status() == 1);
    int menu = usb_control_request("menu");
    int status;
    assert(menu >= 0 && waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    char buf[3] = "";
    assert(recv(menu, buf, sizeof(buf), 0) == 2 && !strcmp(buf, "OK"));
    close(menu);
    assert(!unlink(USB_CONTROL_PATH) && !chdir("/") && !rmdir(dir));
    return 0;
}
