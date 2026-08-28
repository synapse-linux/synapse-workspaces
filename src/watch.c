// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L

#include "workspaces_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define SW_EVENT_MAX 4096

static volatile sig_atomic_t watch_stopping;

static void stop_watch(int signal_number) {
    (void)signal_number;
    watch_stopping = 1;
}

static bool valid_component(const char *value, size_t limit) {
    if (!value || !*value || strlen(value) > limit) return false;
    for (const unsigned char *p = (const unsigned char *)value; *p; p++)
        if (!( (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')
               || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'
               || *p == '.' )) return false;
    return true;
}

static bool safe_absolute_path(const char *path) {
    if (!path || path[0] != '/' || strlen(path) >= SYNAPSE_PATH_MAX) return false;
    const char *cursor = path;
    while (*cursor) {
        while (*cursor == '/') cursor++;
        const char *start = cursor;
        while (*cursor && *cursor != '/') cursor++;
        size_t length = (size_t)(cursor - start);
        if ((length == 1 && start[0] == '.')
            || (length == 2 && start[0] == '.' && start[1] == '.')) return false;
    }
    return true;
}

static int runtime_directory(char *buffer, size_t size) {
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!safe_absolute_path(runtime)) { errno = EINVAL; return -1; }
    int written = snprintf(buffer, size, "%s/synapse-workspaces", runtime);
    if (written < 0 || (size_t)written >= size) {
        errno = EOVERFLOW;
        return -1;
    }
    if (mkdir(buffer, 0700) != 0 && errno != EEXIST) return -1;
    struct stat info;
    if (lstat(buffer, &info) != 0 || !S_ISDIR(info.st_mode)
        || info.st_uid != geteuid() || (info.st_mode & 0077) != 0) {
        errno = EPERM;
        return -1;
    }
    return 0;
}

static int acquire_watch_lock(void) {
    char directory[SYNAPSE_PATH_MAX];
    char path[SYNAPSE_PATH_MAX];
    const char *override = getenv("SYNAPSE_WORKSPACES_WATCH_LOCK");
    if (override && *override) {
        if (!safe_absolute_path(override) || strlen(override) >= sizeof(path)) {
            errno = EINVAL;
            return -1;
        }
        snprintf(path, sizeof(path), "%s", override);
    } else {
        if (runtime_directory(directory, sizeof(directory)) != 0) return -1;
        int written = snprintf(path, sizeof(path), "%s/watch.lock", directory);
        if (written < 0 || (size_t)written >= sizeof(path)) {
            errno = EOVERFLOW;
            return -1;
        }
    }
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    struct stat info;
    if (fstat(fd, &info) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    if (!S_ISREG(info.st_mode) || info.st_uid != geteuid()) {
        close(fd);
        errno = EPERM;
        return -1;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

int sw_watch_status(bool *running) {
    if (!running) { errno = EINVAL; return -1; }
    *running = false;
    char path[SYNAPSE_PATH_MAX];
    const char *override = getenv("SYNAPSE_WORKSPACES_WATCH_LOCK");
    if (override && *override) {
        if (!safe_absolute_path(override) || strlen(override) >= sizeof(path)) return 0;
        snprintf(path, sizeof(path), "%s", override);
    } else {
        const char *runtime = getenv("XDG_RUNTIME_DIR");
        if (!safe_absolute_path(runtime)) return 0;
        int written = snprintf(path, sizeof(path),
                               "%s/synapse-workspaces/watch.lock", runtime);
        if (written < 0 || (size_t)written >= sizeof(path)) return 0;
    }
    int fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    struct stat info;
    if (fstat(fd, &info) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    if (!S_ISREG(info.st_mode) || info.st_uid != geteuid()) {
        close(fd);
        errno = EPERM;
        return -1;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
        (void)flock(fd, LOCK_UN);
    } else if (errno == EWOULDBLOCK || errno == EAGAIN) {
        *running = true;
    } else {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    close(fd);
    return 0;
}

static int event_stream_open(void) {
    const char *override = getenv("SYNAPSE_WORKSPACES_EVENT_STREAM");
    if (override && *override) {
        if (!safe_absolute_path(override)) {
            errno = EINVAL;
            return -1;
        }
        int fd = open(override, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) return -1;
        struct stat info;
        if (fstat(fd, &info) != 0) {
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
        if (!S_ISFIFO(info.st_mode) && !S_ISREG(info.st_mode)) {
            close(fd);
            errno = EINVAL;
            return -1;
        }
        return fd;
    }
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    const char *instance = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (!safe_absolute_path(runtime) || !valid_component(instance, 96)) {
        errno = EINVAL;
        return -1;
    }
    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    int written = snprintf(address.sun_path, sizeof(address.sun_path),
                           "%s/hypr/%s/.socket2.sock", runtime, instance);
    if (written < 0 || (size_t)written >= sizeof(address.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&address, sizeof(address)) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

static bool relevant_event(const char *event) {
    static const char *const prefixes[] = {
        "closewindow>>", "destroyworkspace>>", "movewindow>>", "workspace>>"
    };
    if (!event) return false;
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++)
        if (strncmp(event, prefixes[i], strlen(prefixes[i])) == 0) return true;
    return false;
}

static void settle_event(void) {
    const struct timespec delay = {.tv_sec = 0, .tv_nsec = 50 * 1000 * 1000};
    while (nanosleep(&delay, NULL) != 0 && errno == EINTR && !watch_stopping) {}
}

static int consume_events(int fd, sw_format format, bool once) {
    char event[SW_EVENT_MAX + 1];
    size_t used = 0;
    bool discarding = false;
    while (!watch_stopping) {
        struct pollfd descriptor = {.fd = fd, .events = POLLIN | POLLHUP | POLLERR};
        int ready = poll(&descriptor, 1, 1000);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (ready == 0) continue;
        char chunk[1024];
        ssize_t count = read(fd, chunk, sizeof(chunk));
        if (count < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            return -1;
        }
        if (count == 0) return once ? -1 : 0;
        for (ssize_t i = 0; i < count; i++) {
            if (chunk[i] == '\n') {
                if (!discarding) {
                    event[used] = '\0';
                    if (relevant_event(event)) {
                        settle_event();
                        int result = sw_dedicated_reconcile(format, once);
                        if (once) return result;
                    }
                }
                used = 0;
                discarding = false;
            } else if (!discarding) {
                if (used < SW_EVENT_MAX) event[used++] = chunk[i];
                else { used = 0; discarding = true; }
            }
        }
    }
    return 0;
}

int sw_watch_run(sw_format format, bool once) {
    int lock_fd = acquire_watch_lock();
    if (lock_fd < 0) {
        if (errno == EWOULDBLOCK || errno == EAGAIN) return 0;
        return 1;
    }
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = stop_watch;
    sigemptyset(&action.sa_mask);
    (void)sigaction(SIGTERM, &action, NULL);
    (void)sigaction(SIGINT, &action, NULL);
    (void)sigaction(SIGHUP, &action, NULL);

    int result = 0;
    do {
        int stream = event_stream_open();
        if (stream < 0) {
            if (once) { result = 3; break; }
        } else {
            int reconciled = sw_dedicated_reconcile(format, false);
            if (reconciled != 0 && reconciled != 4) {
                close(stream);
                if (once) { result = reconciled; break; }
                stream = -1;
            } else if (once && reconciled == 4) {
                close(stream);
                result = reconciled;
                break;
            }
            if (stream >= 0) {
                int consumed = consume_events(stream, format, once);
                close(stream);
                if (once) {
                    result = consumed < 0 ? 3 : consumed;
                    break;
                }
            }
        }
        if (!watch_stopping) {
            const struct timespec retry = {.tv_sec = 0, .tv_nsec = 500 * 1000 * 1000};
            (void)nanosleep(&retry, NULL);
        }
    } while (!watch_stopping);
    close(lock_fd);
    return result;
}
