#include "system/usb_control.h"

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef USB_CONTROL_PATH
#define USB_CONTROL_PATH "/tmp/usb_aio_ctl.sock"
#endif

int usb_control_request(const char *command)
{
    struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = USB_CONTROL_PATH };
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    size_t len = strlen(command);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
        send(fd, command, len, MSG_NOSIGNAL) == (ssize_t)len)
        return fd;
    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}

int usb_control_poll(int fd, char *plugin, size_t capacity)
{
    char reply[256];
    ssize_t n = recv(fd, reply, sizeof(reply), MSG_DONTWAIT | MSG_TRUNC);
    if (n < 0 && (errno == EAGAIN || errno == EINTR || errno == EWOULDBLOCK)) return 0;
    if (n < 2 || n >= (ssize_t)sizeof(reply) || memcmp(reply, "OK", 2)) return -1;
    reply[n] = '\0';
    if (!plugin) return n == 2 || reply[2] == ' ' ? 1 : -1;
    const char *flag = strstr(reply, " plugin=");
    const char *func = strstr(reply, " func=");
    if (!flag || !func || !capacity) return -1;
    flag += strlen(" plugin=");
    func += strlen(" func=");
    size_t len = strcspn(func, " ");
    if (!len || len >= capacity || !*flag || (flag[1] && flag[1] != ' ')) return -1;
    if (*flag == '0') len = 0;
    else if (*flag != '1' || *func < 'a' || *func > 'z') return -1;
    memcpy(plugin, func, len);
    plugin[len] = '\0';
    return 1;
}

int usb_control_ble_status(void)
{
    int fd = usb_control_request("status");
    if (fd < 0) return errno == ENOENT || errno == ECONNREFUSED ? 0 : -1;
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    char reply[256];
    ssize_t n = poll(&pfd, 1, 100) > 0 ? recv(fd, reply, sizeof(reply), MSG_TRUNC) : -1;
    close(fd);
    if (n < 3 || n >= (ssize_t)sizeof(reply) || memcmp(reply, "OK ", 3)) return -1;
    reply[n] = '\0';
    // preferred 记录下次插线所用模式，只有 func 才说明当前接管状态。
    const char *func = strstr(reply, " func=");
    if (!func) return -1;
    func += strlen(" func=");
    return !strncmp(func, "ble", 3) && (!func[3] || func[3] == ' ');
}
