#pragma once
#include <sys/utime.h>
#ifdef __cplusplus
extern "C" {
#endif
char *_mktemp(char *name);
int utime(const char *path, const struct utimbuf *times);
#ifdef __cplusplus
}
#endif
