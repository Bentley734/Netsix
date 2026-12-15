/* A PS5-local advisory lock. No network service or periodic disk writes.
 * Keep the descriptor in the app process. Exiting also releases the lock.
 * Call from a single owner thread in each application. */
#pragma once
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#ifndef MEDIA_FOCUS_PATH
#define MEDIA_FOCUS_PATH "/data/fruitbasket/plex-audio.lock"
#endif

static inline int media_focus_file(void)
{
    static int fd = -1;
    if (fd < 0) fd = open(MEDIA_FOCUS_PATH, O_CREAT | O_RDWR, 0666);
    return fd;
}

static inline void media_plex_active(int active)
{
    static int held;
    if (!!active == held) return;
    int fd = media_focus_file();
    if (fd >= 0 && flock(fd, active ? (LOCK_EX | LOCK_NB) : LOCK_UN) == 0)
        held = !!active;
}

static inline int media_plex_playing(void)
{
    int fd = media_focus_file();
    if (fd < 0) return 0;
    if (flock(fd, LOCK_SH | LOCK_NB) != 0) return errno == EWOULDBLOCK || errno == EAGAIN;
    flock(fd, LOCK_UN);
    return 0;
}
