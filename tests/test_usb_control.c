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

int main(void)
{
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
