/* Linux: cc -Isrc $(pkg-config --cflags libdrm) tests/test_ipc_reload.c src/utils/log.c -o test_ipc_reload */
#define _GNU_SOURCE
#include <assert.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include "config.h"

/* 只替换监听路径和处理函数，使用原来的 accept / epoll / 收发循环。 */
#undef APPS_IPC_SOCKET_PATH
#define APPS_IPC_SOCKET_PATH "./ui.sock"
#include "apps/ipc_server.c"

static int report_fd;

int apps_ipc_handler(apps_t *apps, uint8_t *rx, size_t len, uint8_t *tx, size_t cap)
{
    (void)apps;
    assert(len == sizeof(ipc_req_type_t));
    assert(((ipc_req_t *)rx)->type == IPC_REQ_APPS_RELOAD_LIST);
    assert(write(report_fd, "R", 1) == 1);
    ipc_resp_type_t reply = IPC_RESP_OK;
    assert(cap >= sizeof(reply));
    memcpy(tx, &reply, sizeof(reply));
    return sizeof(reply);
}

static int request(const void *data, size_t len)
{
    struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = APPS_IPC_SOCKET_PATH};
    int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    assert(fd >= 0);
    struct timeval timeout = {.tv_sec = 2};
    assert(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    assert(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    assert(send(fd, data, len, MSG_NOSIGNAL) == (ssize_t)len);
    return fd;
}

static void expect_reload(int fd)
{
    struct pollfd p = {.fd = fd, .events = POLLIN};
    char mark;
    assert(poll(&p, 1, 2000) == 1);
    assert(read(fd, &mark, 1) == 1 && mark == 'R');
}

static void control(int report)
{
    ipc_req_type_t reload = IPC_REQ_APPS_RELOAD_LIST;
    int fd = request(&reload, sizeof(reload));
    ipc_resp_type_t reply;
    assert(recv(fd, &reply, sizeof(reply), 0) == sizeof(reply) && reply == IPC_RESP_OK);
    close(fd);
    expect_reload(report);
}

int main(void)
{
    char dir[] = "/tmp/epass-reload-XXXXXX";
    assert(mkdtemp(dir) && chdir(dir) == 0);
    int reports[2];
    assert(pipe(reports) == 0);
    pid_t parent = getpid(), child = fork();
    assert(child >= 0);
    if (!child) {
        assert(prctl(PR_SET_PDEATHSIG, SIGKILL) == 0 && getppid() == parent);
        close(reports[0]);
        report_fd = reports[1];
        apps_t apps = {.ipc_running = 1};
        apps_ipc_server_thread(&apps);
        _exit(1);
    }
    close(reports[1]);
    for (int i = 0; i < 200 && access(APPS_IPC_SOCKET_PATH, F_OK); ++i) usleep(5000);
    control(reports[0]);
    int status;
    assert(kill(child, SIGSTOP) == 0);
    assert(waitpid(child, &status, WUNTRACED) == child && WIFSTOPPED(status));
    /* 模拟客户端已经退出。不能派发同队列里的其他命令或残缺通知。 */
    ipc_req_t leave = {.type = IPC_REQ_APP_EXIT};
    close(request(&leave, sizeof(leave.type) + sizeof(leave.app_exit)));
    ipc_req_type_t reload = IPC_REQ_APPS_RELOAD_LIST;
    uint8_t oversized[APPS_IPC_MAX_MSG + 1] = {0};
    memcpy(oversized, &reload, sizeof(reload));
    close(request(oversized, sizeof(reload) - 1));
    close(request(oversized, sizeof(reload) + 1));
    close(request(oversized, sizeof(oversized)));
    close(request(&reload, sizeof(reload)));
    assert(kill(child, SIGCONT) == 0);
    /* 必须在下一次发包前观察到重扫，否则新请求会掩盖丢通知。 */
    expect_reload(reports[0]);
    control(reports[0]);
    assert(kill(child, SIGTERM) == 0);
    assert(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM);
    close(reports[0]);
    assert(unlink(APPS_IPC_SOCKET_PATH) == 0 && chdir("/") == 0 && rmdir(dir) == 0);
    return 0;
}
