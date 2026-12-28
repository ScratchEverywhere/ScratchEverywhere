#include "pd_api.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>

extern PlaydateAPI *se_pd;

#define SE_FIRST_FD 3
#define SE_MAX_FDS 32

static struct {
    SDFile *file;
    int writable;
} fds[SE_MAX_FDS];

static SDFile *fd_file(int fd) {
    if (fd < SE_FIRST_FD || fd >= SE_FIRST_FD + SE_MAX_FDS) return 0;
    return fds[fd - SE_FIRST_FD].file;
}

void _exit(int code) {
    for (;;)
        se_pd->system->error("exited with code %d.", code);
}
int _kill(int pid, int sig) {
    (void)pid;
    (void)sig;
    return 0;
}
int _getpid(void) { return 1; }

int _isatty(int fd) { return fd >= 0 && fd <= 2; }

static int write_console(const char *buf, int len) {
    static char line[256];
    static int n = 0;
    for (int i = 0; i < len; ++i) {
        if (buf[i] == '\n' || n == (int)sizeof(line) - 1) {
            line[n] = 0;
            se_pd->system->logToConsole("%s", line);
            n = 0;
            if (buf[i] == '\n') continue;
        }
        line[n++] = buf[i];
    }
    return len;
}

int _open(const char *path, int flags, ...) {
    int slot = -1;
    for (int i = 0; i < SE_MAX_FDS; ++i) {
        if (!fds[i].file) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        errno = EMFILE;
        return -1;
    }

    const int acc = flags & O_ACCMODE;
    FileOptions mode;
    if (acc == O_RDONLY) mode = (FileOptions)(kFileRead | kFileReadData);
    else if (flags & O_APPEND) mode = kFileAppend;
    else mode = kFileWrite;

    SDFile *f = se_pd->file->open(path, mode);
    if (!f) {
        errno = ENOENT;
        return -1;
    }
    fds[slot].file = f;
    fds[slot].writable = acc != O_RDONLY;
    return slot + SE_FIRST_FD;
}

int _close(int fd) {
    SDFile *f = fd_file(fd);
    if (!f) {
        errno = EBADF;
        return -1;
    }
    se_pd->file->close(f);
    fds[fd - SE_FIRST_FD].file = 0;
    return 0;
}

int _read(int fd, char *buf, int len) {
    SDFile *f = fd_file(fd);
    if (!f) {
        errno = EBADF;
        return -1;
    }
    int n = se_pd->file->read(f, buf, (unsigned int)len);
    if (n < 0) {
        errno = EIO;
        return -1;
    }
    return n;
}

int _write(int fd, const char *buf, int len) {
    if (fd == 1 || fd == 2) return write_console(buf, len);
    SDFile *f = fd_file(fd);
    if (!f || !fds[fd - SE_FIRST_FD].writable) {
        errno = EBADF;
        return -1;
    }
    int n = se_pd->file->write(f, buf, (unsigned int)len);
    if (n < 0) {
        errno = EIO;
        return -1;
    }
    return n;
}

int _lseek(int fd, int off, int whence) {
    SDFile *f = fd_file(fd);
    if (!f) {
        errno = ESPIPE;
        return -1;
    }
    if (se_pd->file->seek(f, off, whence) < 0) {
        errno = EINVAL;
        return -1;
    }
    return se_pd->file->tell(f);
}

int _fstat(int fd, struct stat *st) {
    memset(st, 0, sizeof(*st));
    if (fd >= 0 && fd <= 2) {
        st->st_mode = S_IFCHR;
        return 0;
    }
    SDFile *f = fd_file(fd);
    if (!f) {
        errno = EBADF;
        return -1;
    }
    st->st_mode = S_IFREG | 0644;
    const int here = se_pd->file->tell(f);
    if (se_pd->file->seek(f, 0, SEEK_END) == 0) {
        st->st_size = se_pd->file->tell(f);
        se_pd->file->seek(f, here, SEEK_SET);
    }
    st->st_blksize = 512;
    return 0;
}

static long days_from_civil(long y, unsigned m, unsigned d) {
    y -= m <= 2;
    const long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}

int _stat(const char *path, struct stat *st) {
    FileStat fs;
    if (se_pd->file->stat(path, &fs) != 0) {
        errno = ENOENT;
        return -1;
    }
    memset(st, 0, sizeof(*st));
    st->st_mode = fs.isdir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    st->st_mtime = days_from_civil(fs.m_year, fs.m_month, fs.m_day) * 86400L + fs.m_hour * 3600L + fs.m_minute * 60L + fs.m_second;
    st->st_size = fs.size;
    st->st_nlink = 1;
    st->st_blksize = 512;
    return 0;
}

int _unlink(const char *path) {
    if (se_pd->file->unlink(path, 0) != 0) {
        errno = ENOENT;
        return -1;
    }
    return 0;
}

int _rename(const char *from, const char *to) {
    if (se_pd->file->rename(from, to) != 0) {
        errno = EIO;
        return -1;
    }
    return 0;
}

int _link(const char *a, const char *b) {
    (void)a;
    (void)b;
    errno = EMLINK;
    return -1;
}

int mkdir(const char *path, mode_t mode) {
    (void)mode;
    FileStat fs;
    if (se_pd->file->stat(path, &fs) == 0) {
        errno = EEXIST;
        return -1;
    }
    if (se_pd->file->mkdir(path) != 0) {
        errno = EIO;
        return -1;
    }
    return 0;
}

int rmdir(const char *path) {
    if (se_pd->file->unlink(path, 0) != 0) {
        errno = ENOTEMPTY;
        return -1;
    }
    return 0;
}

int _gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    if (tv) {
        unsigned int ms = 0;
        tv->tv_sec = se_pd->system->getSecondsSinceEpoch(&ms);
        tv->tv_usec = (long)ms * 1000;
    }
    return 0;
}

char *getenv(const char *name) {
    (void)name;
    return NULL;
}

int _getentropy(void *buf, size_t len) {
    static unsigned long long counter = 0;
    unsigned int ms = 0;
    const unsigned int seconds = se_pd->system->getSecondsSinceEpoch(&ms);
    unsigned long long state = ((unsigned long long)seconds << 32) ^ ((unsigned long long)ms << 12) ^ se_pd->system->getCurrentTimeMilliseconds() ^ (counter += 0x9E3779B97F4A7C15ULL);
    unsigned char *out = (unsigned char *)buf;
    for (size_t i = 0; i < len; i++) {
        if ((i & 7) == 0) {
            state += 0x9E3779B97F4A7C15ULL;
            unsigned long long z = state;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
            state = z ^ (z >> 31);
        }
        out[i] = (unsigned char)(state >> ((i & 7) * 8));
    }
    return 0;
}

struct utimbuf;
int utime(const char *path, const struct utimbuf *times) {
    (void)path;
    (void)times;
    return 0;
}
