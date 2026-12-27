#define BG_HANDOFF_DIR "."
#include "apps/bg_handoff.h"
#include <assert.h>
#include <signal.h>
#include <sys/wait.h>

int main(void)
{
    char dir[]="/tmp/epass-bg-test.XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    int ready[2];
    assert(pipe(ready)==0);
    int pid=fork();
    assert(pid>=0);
    if (!pid) {
        alarm(8);
        close(ready[0]);
        assert(!setpgid(0,0));
        assert(write(ready[1],"1",1)==1);
        pause();
        _exit(0);
    }
    close(ready[1]);
    char byte;
    assert(read(ready[0],&byte,1)==1);
    close(ready[0]);
    assert(bg_save("test","/proc/self/exe",pid));
    assert(bg_restore("other","/proc/self/exe")==-1);
    assert(bg_restore("test","/proc/self/exe")==pid);
    assert(bg_restore("test","/proc/self/exe")==-1);
    assert(bg_save("test","/proc/self/exe",pid));
    assert(bg_restore("test","/bin/sh")==-1);
    assert(bg_save("test","/proc/self/exe",pid));
    kill(pid,SIGTERM);
    assert(waitpid(pid,NULL,0)==pid);
    assert(bg_restore("test","/proc/self/exe")==-1);
    assert(!chdir("/") && !rmdir(dir));
    return 0;
}
