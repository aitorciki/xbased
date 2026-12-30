/*
 * xbased — Android's shared storage: a file just written keeps its length.
 *
 * /storage/emulated is a FUSE mount of the system's media service, whose
 * reads and writes go straight to the file below it (Android 12 on). As a
 * file is made, the service has the kernel forget its name, and the next
 * look at it by name (the service's own, a few ms later) makes the kernel a
 * second record of the file, with the length it has at that moment. What is
 * still being written goes on through the first one, so the second never
 * hears of it: from the file's close on its name answers a length of 0, of
 * its first piece or of half of it, until the phone lets the record go from
 * its memory. The data is all there, only the length is wrong; what goes by
 * it (a saved state, a copy of a game's cache, a game's save, the settings)
 * finds the file cut or empty. 3 to 4 of 100 files made and closed at once
 * were so on a Snapdragon 888 with Android 14, small and large ones alike,
 * and a render scale changed in a game's menu ended in the dashboard: the
 * state to go on from missed a copy written a second before.
 *
 * So as a file that could be written is closed, it's looked at by its name,
 * and one with another length gets the right one. Under close and fclose
 * themselves (the linker's --wrap, cmake/app_win.cmake): every file xbased
 * writes, a game's own included, goes through them.
 */
#include "native/core/nc.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#define FUSE_MAGIC 0x65735546

int __real_close(int fd);
int __real_fclose(FILE *f);
int __wrap_close(int fd);
int __wrap_fclose(FILE *f);

typedef struct Written {
    char path[1024];
    struct stat st;
} Written;

/* fd, about to be closed, is a file on the shared storage open for writing:
 * its name, and what it is now (its own descriptor has the right length) */
static bool written(int fd, Written *w)
{
    static const char k_gone[] = " (deleted)";      /* what its name reads as once forgotten */
    const int how = fcntl(fd, F_GETFL);
    struct statfs fs;
    if (how < 0 || (how & O_ACCMODE) == O_RDONLY || fstatfs(fd, &fs) != 0 || (uint32_t)fs.f_type != FUSE_MAGIC ||
        fstat(fd, &w->st) != 0 || !S_ISREG(w->st.st_mode)) {
        return false;
    }
    char link[40];
    snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, w->path, sizeof(w->path) - 1);
    if (n <= 0 || n >= (ssize_t)sizeof(w->path) - 1) {
        return false;
    }
    const ssize_t g = (ssize_t)sizeof(k_gone) - 1;
    if (n > g && !memcmp(w->path + n - g, k_gone, (size_t)g)) {
        n -= g;
    }
    w->path[n] = 0;
    return true;
}

/* It's closed: the length its name has put right. Only for that same file,
 * and only a length its data bears out (reads go to the file below whatever
 * the record says): what another descriptor has done to it since stays. */
static void length_kept(const Written *w)
{
    const off_t size = w->st.st_size;
    struct stat st;
    if (stat(w->path, &st) != 0 || st.st_size == size || st.st_ino != w->st.st_ino || st.st_dev != w->st.st_dev) {
        return;
    }
    const int fd = open(w->path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        return;
    }
    char c;
    if ((!size || pread(fd, &c, 1, size - 1) == 1) && pread(fd, &c, 1, size) == 0 && ftruncate(fd, size) == 0) {
        const struct timespec t[2] = { w->st.st_atim, w->st.st_mtim };
        futimens(fd, t);
        static atomic_int told;
        if (atomic_fetch_add(&told, 1) < 8) {
            nc_log("xbased-app", "%s: the phone had %lld of its %lld bytes as it was closed, put right", w->path,
                   (long long)st.st_size, (long long)size);
        }
    }
    __real_close(fd);
}

int __wrap_close(int fd)
{
    Written w;
    const int was = errno;
    const bool look = written(fd, &w);
    errno = was;
    const int r = __real_close(fd);
    if (look) {
        const int err = errno;
        length_kept(&w);
        errno = err;
    }
    return r;
}

int __wrap_fclose(FILE *f)
{
    Written w;
    const int was = errno;
    const int fd = f ? fileno(f) : -1;
    const bool look = fd >= 0 && (fcntl(fd, F_GETFL) & O_ACCMODE) != O_RDONLY && fflush(f) == 0 && written(fd, &w);
    errno = was;
    const int r = __real_fclose(f);
    if (look) {
        const int err = errno;
        length_kept(&w);
        errno = err;
    }
    return r;
}
