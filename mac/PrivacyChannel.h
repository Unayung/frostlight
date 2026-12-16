#pragma once
#include "PrivacyPolicy.h"
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <unistd.h>

// Private inherited descriptors only. No filesystem listener or network endpoint.
// The shared file description keeps the exclusive lease until BOTH processes exit.
enum { GuardSocket = 3, GuardLease = 4, GuardPulse = 'P', GuardReady = 255 };
typedef struct {
    int64_t tag;
    uint32_t target, temporary;
} GuardHello;

static inline bool guardLease(int fd, bool exclusive) {
    return flock(fd, (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB) == 0;
}

static inline bool guardWrite(int fd, uint8_t value) {
    return send(fd, &value, 1, MSG_DONTWAIT | MSG_NOSIGNAL) == 1;
}

// Isolate the helper from SSH, encoder, and all unrelated worker descriptors.
static inline int guardSpawn(const char *path, int lease, pid_t *pid) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair))
        return -1;
    int child = fcntl(pair[1], F_DUPFD_CLOEXEC, GuardLease + 1);
    close(pair[1]);
    int duplicate = fcntl(lease, F_DUPFD_CLOEXEC, GuardLease + 1);
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    int error = posix_spawn_file_actions_init(&actions);
    if (!error) {
        error = posix_spawnattr_init(&attr);
        if (!error) {
            char *argv[] = {(char *)path, "--privacy-helper", NULL};
            extern char **environ;
            error = child < 0 || duplicate < 0 ||
                    posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT) ||
                    posix_spawn_file_actions_adddup2(&actions, child, GuardSocket) ||
                    posix_spawn_file_actions_adddup2(&actions, duplicate, GuardLease) ||
                    posix_spawn(pid, path, &actions, &attr, argv, environ);
            posix_spawnattr_destroy(&attr);
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    if (child >= 0)
        close(child);
    if (duplicate >= 0)
        close(duplicate);
    if (error) {
        close(pair[0]);
        return -1;
    }
    return pair[0];
}
