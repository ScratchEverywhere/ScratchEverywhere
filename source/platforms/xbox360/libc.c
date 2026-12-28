#include <errno.h>
#include <stdlib.h>
#include <sys/times.h>
#include <sys/wait.h>
#include <unistd.h>

// A title has no shell or child processes. Do not let newlib report a shell as
// available, or pretend that an attempted process operation succeeded.
int system(const char *command) {
    if (command == NULL) return 0;
    errno = ENOSYS;
    return -1;
}

int execve(const char *path, char *const argv[], char *const envp[]) {
    (void)path;
    (void)argv;
    (void)envp;
    errno = ENOSYS;
    return -1;
}

pid_t fork(void) {
    errno = ENOSYS;
    return (pid_t)-1;
}

pid_t wait(int *status) {
    (void)status;
    errno = ENOSYS;
    return (pid_t)-1;
}

// xsdk exposes elapsed clocks, not process CPU accounting. newlib's clock()
// propagates this failure; substituting CLOCK_MONOTONIC would change semantics.
clock_t times(struct tms *buffer) {
    (void)buffer;
    errno = ENOSYS;
    return (clock_t)-1;
}
