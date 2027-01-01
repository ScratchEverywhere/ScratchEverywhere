#include "pd_api.h"
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

extern PlaydateAPI *se_pd;

struct se_dir {
    char (*names)[256];
    size_t count, cap, pos;
    struct dirent ent;
};

static void collect(const char *name, void *userdata) {
    struct se_dir *d = (struct se_dir *)userdata;
    if (d->count == d->cap) {
        size_t cap = d->cap ? d->cap * 2 : 16;
        void *p = realloc(d->names, cap * sizeof(*d->names));
        if (!p) return;
        d->names = p;
        d->cap = cap;
    }
    strncpy(d->names[d->count], name, 255);
    d->names[d->count][255] = 0;
    ++d->count;
}

DIR *opendir(const char *path) {
    FileStat fs;
    if (se_pd->file->stat(path, &fs) != 0 || !fs.isdir) {
        errno = ENOENT;
        return NULL;
    }
    struct se_dir *d = calloc(1, sizeof(*d));
    if (!d) {
        errno = ENOMEM;
        return NULL;
    }
    if (se_pd->file->listfiles(path, collect, d, 1) != 0) {
        free(d->names);
        free(d);
        errno = EIO;
        return NULL;
    }
    return d;
}

struct dirent *readdir(DIR *d) {
    if (d->pos >= d->count) return NULL;
    const char *name = d->names[d->pos++];
    size_t len = strlen(name);
    d->ent.d_type = DT_REG;
    if (len && name[len - 1] == '/') {
        d->ent.d_type = DT_DIR;
        --len;
    }
    memcpy(d->ent.d_name, name, len);
    d->ent.d_name[len] = 0;
    return &d->ent;
}

int closedir(DIR *d) {
    if (d) {
        free(d->names);
        free(d);
    }
    return 0;
}
