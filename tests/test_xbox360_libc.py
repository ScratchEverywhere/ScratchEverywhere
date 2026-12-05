#!/usr/bin/env python3
"""Verify the Xbox 360 libc compatibility shim refuses unsupported operations."""
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="xbox360-libc-") as directory:
    work = pathlib.Path(directory)
    (work / "test.c").write_text(r'''
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <sys/times.h>
#include <sys/wait.h>
#include <unistd.h>
int main(void) {
    errno = EDOM;
    assert(system(NULL) == 0 && errno == EDOM);
    errno = 0;
    assert(system("echo must-not-run") == -1 && errno == ENOSYS);
    errno = 0;
    assert(system("") == -1 && errno == ENOSYS);
    char *args[] = {"must-not-run", NULL};
    errno = 0;
    assert(execve("/must-not-run", args, args) == -1 && errno == ENOSYS);
    errno = 0;
    assert(fork() == (pid_t)-1 && errno == ENOSYS);
    int status = 12345;
    errno = 0;
    assert(wait(&status) == (pid_t)-1 && errno == ENOSYS && status == 12345);
    struct tms cpu = {1, 2, 3, 4};
    errno = 0;
    assert(times(&cpu) == (clock_t)-1 && errno == ENOSYS);
    assert(cpu.tms_utime == 1 && cpu.tms_stime == 2 && cpu.tms_cutime == 3 && cpu.tms_cstime == 4);
    errno = 0;
    assert(times(NULL) == (clock_t)-1 && errno == ENOSYS);
    return 0;
}
''')
    binary = work / "test"
    subprocess.run(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                    str(work / "test.c"), str(ROOT / "source/platforms/xbox360/libc.c"), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("PASS: no shell, ENOSYS for process creation/execution/wait and CPU accounting; failure outputs unchanged")
