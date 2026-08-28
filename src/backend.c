// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L

#include "workspaces_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <json-c/json.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int64_t monotonic_ms(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) return -1;
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

int sw_run_capture(char *const argv[], char **output, size_t *size_out, int timeout_ms) {
    if (!argv || !argv[0] || !output || !size_out || timeout_ms < 1 || timeout_ms > 10000) {
        errno = EINVAL;
        return -1;
    }
    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;
    if (fcntl(pipefd[0], F_SETFD, FD_CLOEXEC) != 0
        || fcntl(pipefd[1], F_SETFD, FD_CLOEXEC) != 0) {
        int saved = errno;
        close(pipefd[0]); close(pipefd[1]); errno = saved;
        return -1;
    }
    pid_t child = fork();
    if (child < 0) {
        int saved = errno;
        close(pipefd[0]); close(pipefd[1]); errno = saved;
        return -1;
    }
    if (child == 0) {
        int nullfd = open("/dev/null", O_WRONLY | O_CLOEXEC);
        (void)dup2(pipefd[1], STDOUT_FILENO);
        if (nullfd >= 0) (void)dup2(nullfd, STDERR_FILENO);
        close(pipefd[0]); close(pipefd[1]);
        if (nullfd > STDERR_FILENO) close(nullfd);
        if (strchr(argv[0], '/')) execv(argv[0], argv);
        else execvp(argv[0], argv);
        _exit(127);
    }
    close(pipefd[1]);
    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) (void)fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);
    char *data = malloc(4096);
    if (!data) {
        close(pipefd[0]); kill(child, SIGKILL); (void)waitpid(child, NULL, 0);
        return -1;
    }
    size_t used = 0, capacity = 4095;
    bool eof = false;
    bool child_done = false;
    int status = 0;
    int64_t started = monotonic_ms();
    for (;;) {
        if (!eof) {
            struct pollfd descriptor = {.fd = pipefd[0], .events = POLLIN | POLLHUP};
            (void)poll(&descriptor, 1, 20);
            for (;;) {
                if (used == capacity) {
                    if (capacity >= SW_CAPTURE_MAX) {
                        errno = EFBIG;
                        goto fail;
                    }
                    size_t next = capacity * 2 + 1;
                    if (next > SW_CAPTURE_MAX) next = SW_CAPTURE_MAX;
                    char *grown = realloc(data, next + 1);
                    if (!grown) goto fail;
                    data = grown; capacity = next;
                }
                ssize_t count = read(pipefd[0], data + used, capacity - used);
                if (count > 0) { used += (size_t)count; continue; }
                if (count == 0) eof = true;
                else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) goto fail;
                break;
            }
        }
        if (!child_done) {
            pid_t result = waitpid(child, &status, WNOHANG);
            if (result == child) child_done = true;
            else if (result < 0) goto fail_no_child;
        }
        if (child_done && eof) break;
        int64_t now = monotonic_ms();
        if (started < 0 || now < 0 || now - started > timeout_ms) {
            errno = ETIMEDOUT;
            goto fail;
        }
    }
    close(pipefd[0]);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        free(data);
        errno = EIO;
        return -1;
    }
    data[used] = '\0';
    *output = data;
    *size_out = used;
    return 0;

fail:
    {
        int saved = errno;
        kill(child, SIGKILL);
        (void)waitpid(child, NULL, 0);
        close(pipefd[0]);
        free(data);
        errno = saved;
        return -1;
    }
fail_no_child:
    {
        int saved = errno;
        close(pipefd[0]);
        free(data);
        errno = saved;
        return -1;
    }
}

static const char *hyprctl_command(void) {
    const char *value = getenv("SYNAPSE_WORKSPACES_HYPRCTL");
    if (!value || !*value) return "hyprctl";
    if (value[0] != '/' || strlen(value) >= SYNAPSE_PATH_MAX) return NULL;
    return value;
}

static const char *hyprland_command(void) {
    const char *value = getenv("SYNAPSE_WORKSPACES_HYPRLAND");
    if (!value || !*value) return "Hyprland";
    if (value[0] != '/' || strlen(value) >= SYNAPSE_PATH_MAX) return NULL;
    return value;
}

static const char *quickshell_command(void) {
    const char *value = getenv("SYNAPSE_WORKSPACES_QS");
    if (!value || !*value) return "qs";
    if (value[0] != '/' || strlen(value) >= SYNAPSE_PATH_MAX) return NULL;
    return value;
}

static json_object *parse_json(const char *data, size_t size) {
    json_tokener *tokener = json_tokener_new();
    if (!tokener) return NULL;
    json_object *root = json_tokener_parse_ex(tokener, data, (int)size);
    enum json_tokener_error error = json_tokener_get_error(tokener);
    json_tokener_free(tokener);
    if (!root || error != json_tokener_success) {
        if (root) json_object_put(root);
        return NULL;
    }
    return root;
}

static bool valid_window_address(const char *value) {
    if (!value || strncmp(value, "0x", 2) != 0) return false;
    size_t length = strlen(value);
    if (length < 3 || length > SW_ADDRESS_MAX) return false;
    for (size_t i = 2; i < length; i++)
        if (!((value[i] >= '0' && value[i] <= '9')
              || (value[i] >= 'a' && value[i] <= 'f')
              || (value[i] >= 'A' && value[i] <= 'F'))) return false;
    return true;
}

static uint64_t fnv1a_update(uint64_t hash, const void *data, size_t size) {
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size; i++) {
        hash ^= bytes[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static int window_ref_build(const char *address, int64_t pid, const char *stable_id,
                            char *buffer, size_t size) {
    if (!valid_window_address(address) || pid < 1 || !stable_id || !buffer || size < 19) {
        errno = EINVAL;
        return -1;
    }
    uint64_t hash = UINT64_C(1469598103934665603);
    hash = fnv1a_update(hash, address, strlen(address));
    const unsigned char separator = 0;
    hash = fnv1a_update(hash, &separator, 1);
    hash = fnv1a_update(hash, &pid, sizeof(pid));
    hash = fnv1a_update(hash, &separator, 1);
    hash = fnv1a_update(hash, stable_id, strlen(stable_id));
    int written = snprintf(buffer, size, "w-%016" PRIx64, hash);
    if (written != 18 || (size_t)written >= size) {
        errno = EOVERFLOW;
        return -1;
    }
    return 0;
}

static bool valid_window_ref(const char *value) {
    if (!value || strlen(value) != 18 || strncmp(value, "w-", 2) != 0) return false;
    for (size_t i = 2; i < 18; i++)
        if (!((value[i] >= '0' && value[i] <= '9')
              || (value[i] >= 'a' && value[i] <= 'f'))) return false;
    return true;
}

static bool window_from_json(json_object *root, sw_window_observation *window) {
    if (!root || !window || !json_object_is_type(root, json_type_object)) return false;
    memset(window, 0, sizeof(*window));
    json_object *address = NULL, *mapped = NULL, *hidden = NULL, *pinned = NULL,
                *workspace = NULL, *workspace_id = NULL, *workspace_name = NULL,
                *pid = NULL, *fullscreen = NULL, *fullscreen_client = NULL,
                *stable_id = NULL;
    bool ok = json_object_object_get_ex(root, "address", &address)
        && json_object_is_type(address, json_type_string)
        && valid_window_address(json_object_get_string(address))
        && json_object_object_get_ex(root, "mapped", &mapped)
        && json_object_is_type(mapped, json_type_boolean)
        && json_object_object_get_ex(root, "hidden", &hidden)
        && json_object_is_type(hidden, json_type_boolean)
        && json_object_object_get_ex(root, "pinned", &pinned)
        && json_object_is_type(pinned, json_type_boolean)
        && json_object_object_get_ex(root, "workspace", &workspace)
        && json_object_is_type(workspace, json_type_object)
        && json_object_object_get_ex(workspace, "id", &workspace_id)
        && json_object_is_type(workspace_id, json_type_int)
        && json_object_object_get_ex(workspace, "name", &workspace_name)
        && json_object_is_type(workspace_name, json_type_string)
        && strlen(json_object_get_string(workspace_name)) <= SW_NAME_MAX
        && json_object_object_get_ex(root, "pid", &pid)
        && json_object_is_type(pid, json_type_int)
        && json_object_get_int64(pid) >= 1
        && json_object_object_get_ex(root, "fullscreen", &fullscreen)
        && json_object_is_type(fullscreen, json_type_int)
        && json_object_get_int(fullscreen) >= 0 && json_object_get_int(fullscreen) <= 2
        && json_object_object_get_ex(root, "fullscreenClient", &fullscreen_client)
        && json_object_is_type(fullscreen_client, json_type_int)
        && json_object_get_int(fullscreen_client) >= 0
        && json_object_get_int(fullscreen_client) <= 2;
    const char *stable_value = "";
    if (json_object_object_get_ex(root, "stableId", &stable_id)) {
        if (!json_object_is_type(stable_id, json_type_string)
            || strlen(json_object_get_string(stable_id)) > SW_STABLE_ID_MAX) ok = false;
        else stable_value = json_object_get_string(stable_id);
    }
    if (!ok) return false;
    snprintf(window->address, sizeof(window->address), "%s", json_object_get_string(address));
    snprintf(window->workspace, sizeof(window->workspace), "%s",
             json_object_get_string(workspace_name));
    snprintf(window->stable_id, sizeof(window->stable_id), "%s", stable_value);
    window->mapped = json_object_get_boolean(mapped);
    window->hidden = json_object_get_boolean(hidden);
    window->pinned = json_object_get_boolean(pinned);
    window->workspace_id = json_object_get_int(workspace_id);
    window->pid = json_object_get_int64(pid);
    window->fullscreen = json_object_get_int(fullscreen);
    window->fullscreen_client = json_object_get_int(fullscreen_client);
    if (window_ref_build(window->address, window->pid, window->stable_id,
                         window->ref, sizeof(window->ref)) != 0) return false;
    window->available = true;
    return true;
}

int sw_backend_active_window(sw_window_observation *window) {
    if (!window) { errno = EINVAL; return -1; }
    memset(window, 0, sizeof(*window));
    const char *command = hyprctl_command();
    if (!command) { errno = EINVAL; return -1; }
    char *output = NULL;
    size_t size = 0;
    char *arguments[] = {(char *)command, "-j", "activewindow", NULL};
    if (sw_run_capture(arguments, &output, &size, 2000) != 0) {
        free(output);
        return 0;
    }
    json_object *root = parse_json(output, size);
    free(output);
    if (root) (void)window_from_json(root, window);
    if (root) json_object_put(root);
    return 0;
}

int sw_backend_window_by_ref(const char *window_ref, sw_window_observation *window) {
    if (!valid_window_ref(window_ref) || !window) { errno = EINVAL; return -1; }
    memset(window, 0, sizeof(*window));
    const char *command = hyprctl_command();
    if (!command) { errno = EINVAL; return -1; }
    char *output = NULL;
    size_t size = 0;
    char *arguments[] = {(char *)command, "-j", "clients", NULL};
    if (sw_run_capture(arguments, &output, &size, 2000) != 0) {
        free(output);
        return -1;
    }
    json_object *root = parse_json(output, size);
    free(output);
    if (!root || !json_object_is_type(root, json_type_array)) {
        if (root) json_object_put(root);
        errno = EPROTO;
        return -1;
    }
    bool found = false;
    for (size_t i = 0; i < json_object_array_length(root); i++) {
        sw_window_observation candidate;
        if (!window_from_json(json_object_array_get_idx(root, i), &candidate)) {
            json_object_put(root);
            errno = EPROTO;
            return -1;
        }
        if (strcmp(candidate.ref, window_ref) != 0) continue;
        if (found) {
            json_object_put(root);
            errno = EEXIST;
            return -1;
        }
        *window = candidate;
        found = true;
    }
    json_object_put(root);
    return 0;
}

int sw_backend_snapshot_load(sw_backend_snapshot *snapshot) {
    if (!snapshot) {
        errno = EINVAL;
        return -1;
    }
    memset(snapshot, 0, sizeof(*snapshot));
    const char *command = hyprctl_command();
    if (!command) {
        errno = EINVAL;
        return -1;
    }
    char *workspace_output = NULL, *monitor_output = NULL;
    size_t workspace_size = 0, monitor_size = 0;
    char *workspace_argv[] = {(char *)command, "-j", "workspaces", NULL};
    char *monitor_argv[] = {(char *)command, "-j", "monitors", NULL};
    if (sw_run_capture(workspace_argv, &workspace_output, &workspace_size, 2000) != 0
        || sw_run_capture(monitor_argv, &monitor_output, &monitor_size, 2000) != 0) {
        free(workspace_output); free(monitor_output);
        return 0;
    }
    json_object *workspaces = parse_json(workspace_output, workspace_size);
    json_object *monitors = parse_json(monitor_output, monitor_size);
    free(workspace_output); free(monitor_output);
    if (!workspaces || !monitors || !json_object_is_type(workspaces, json_type_array)
        || !json_object_is_type(monitors, json_type_array)) {
        if (workspaces) json_object_put(workspaces);
        if (monitors) json_object_put(monitors);
        return 0;
    }
    size_t count = json_object_array_length(workspaces);
    if (count > SW_OBS_MAX) goto invalid_snapshot;
    for (size_t i = 0; i < count; i++) {
        json_object *entry = json_object_array_get_idx(workspaces, i);
        json_object *id = NULL, *name = NULL, *windows = NULL;
        if (!entry || !json_object_is_type(entry, json_type_object)
            || !json_object_object_get_ex(entry, "id", &id)
            || !json_object_is_type(id, json_type_int)
            || !json_object_object_get_ex(entry, "name", &name)
            || !json_object_is_type(name, json_type_string)
            || !json_object_object_get_ex(entry, "windows", &windows)
            || !json_object_is_type(windows, json_type_int)
            || json_object_get_int(windows) < 0) goto invalid_snapshot;
        const char *name_value = json_object_get_string(name);
        if (strlen(name_value) > SW_NAME_MAX) goto invalid_snapshot;
        for (size_t j = 0; j < snapshot->workspace_count; j++)
            if (strcmp(snapshot->workspaces[j].name, name_value) == 0)
                goto invalid_snapshot;
        sw_workspace_observation *target = &snapshot->workspaces[snapshot->workspace_count++];
        target->id = json_object_get_int(id);
        target->windows = json_object_get_int(windows);
        snprintf(target->name, sizeof(target->name), "%s", name_value);
    }
    bool found_focused = false;
    for (size_t i = 0; i < json_object_array_length(monitors); i++) {
        json_object *entry = json_object_array_get_idx(monitors, i);
        json_object *focused = NULL, *active = NULL, *id = NULL, *name = NULL;
        if (!entry || !json_object_is_type(entry, json_type_object)
            || !json_object_object_get_ex(entry, "focused", &focused)
            || !json_object_is_type(focused, json_type_boolean)) goto invalid_snapshot;
        if (!json_object_get_boolean(focused)) continue;
        if (found_focused || !json_object_object_get_ex(entry, "activeWorkspace", &active)
            || !json_object_is_type(active, json_type_object)
            || !json_object_object_get_ex(active, "id", &id)
            || !json_object_object_get_ex(active, "name", &name)
            || !json_object_is_type(id, json_type_int)
            || !json_object_is_type(name, json_type_string)
            || strlen(json_object_get_string(name)) > SW_NAME_MAX)
            goto invalid_snapshot;
        snapshot->current_id = json_object_get_int(id);
        snprintf(snapshot->current_name, sizeof(snapshot->current_name), "%s",
                 json_object_get_string(name));
        found_focused = true;
    }
    if (!found_focused || !sw_backend_find(snapshot, snapshot->current_name))
        goto invalid_snapshot;
    snapshot->available = true;
    json_object_put(workspaces);
    json_object_put(monitors);
    return 0;

invalid_snapshot:
    memset(snapshot, 0, sizeof(*snapshot));
    json_object_put(workspaces);
    json_object_put(monitors);
    return 0;
}

static int hyprctl_simple(char *const arguments[]) {
    char *output = NULL;
    size_t size = 0;
    int result = sw_run_capture(arguments, &output, &size, 2000);
    free(output);
    return result;
}

typedef enum {
    SW_HYPR_DISPATCH_UNKNOWN = 0,
    SW_HYPR_DISPATCH_LEGACY,
    SW_HYPR_DISPATCH_LUA
} sw_hypr_dispatch_mode;

static sw_hypr_dispatch_mode detected_dispatch_mode = SW_HYPR_DISPATCH_UNKNOWN;

static bool valid_workspace_selector(const char *value) {
    if (!value) return false;
    if (value[0] >= '1' && value[0] <= '4' && value[1] == '\0') return true;
    static const char prefix[] = "name:synapse-child-b";
    size_t prefix_size = sizeof(prefix) - 1;
    if (strncmp(value, prefix, prefix_size) != 0) return false;
    const char *cursor = value + prefix_size;
    if (cursor[0] < '1' || cursor[0] > '4' || cursor[1] != '-'
        || cursor[2] != 'c' || cursor[3] < '1' || cursor[3] > '9') return false;
    cursor += 4;
    size_t digits = 1;
    while (*cursor) {
        if (*cursor < '0' || *cursor > '9' || ++digits > 7) return false;
        cursor++;
    }
    return true;
}

static int hypr_dispatch_mode(const char *command, sw_hypr_dispatch_mode *mode_out) {
    if (!command || !mode_out) {
        errno = EINVAL;
        return -1;
    }
    const char *forced = getenv("SYNAPSE_WORKSPACES_HYPR_DISPATCH");
    if (forced && *forced) {
        if (strcmp(forced, "legacy") == 0) *mode_out = SW_HYPR_DISPATCH_LEGACY;
        else if (strcmp(forced, "lua") == 0) *mode_out = SW_HYPR_DISPATCH_LUA;
        else {
            errno = EINVAL;
            return -1;
        }
        return 0;
    }
    if (detected_dispatch_mode != SW_HYPR_DISPATCH_UNKNOWN) {
        *mode_out = detected_dispatch_mode;
        return 0;
    }
    char *probe[] = {(char *)command, "dispatch", "hl.dsp.no_op()", NULL};
    char *output = NULL;
    size_t size = 0;
    int result = sw_run_capture(probe, &output, &size, 2000);
    bool accepted = result == 0 && output
        && ((size == 2 && memcmp(output, "ok", 2) == 0)
            || (size == 3 && memcmp(output, "ok\n", 3) == 0));
    free(output);
    detected_dispatch_mode = accepted
        ? SW_HYPR_DISPATCH_LUA : SW_HYPR_DISPATCH_LEGACY;
    *mode_out = detected_dispatch_mode;
    errno = 0;
    return 0;
}

static int hypr_dispatch_exact(char *const arguments[]) {
    char *output = NULL;
    size_t size = 0;
    int result = sw_run_capture(arguments, &output, &size, 2000);
    bool accepted = result == 0 && output
        && ((size == 2 && memcmp(output, "ok", 2) == 0)
            || (size == 3 && memcmp(output, "ok\n", 3) == 0));
    free(output);
    if (!accepted) {
        errno = EIO;
        return -1;
    }
    return 0;
}

static int hypr_dispatch_lua(const char *command, char *expression) {
    char *arguments[] = {(char *)command, "dispatch", expression, NULL};
    return hypr_dispatch_exact(arguments);
}

int sw_backend_dispatch_workspace(const char *workspace) {
    const char *command = hyprctl_command();
    if (!command || !valid_workspace_selector(workspace)) {
        errno = EINVAL;
        return -1;
    }
    sw_hypr_dispatch_mode mode = SW_HYPR_DISPATCH_UNKNOWN;
    if (hypr_dispatch_mode(command, &mode) != 0) return -1;
    if (mode == SW_HYPR_DISPATCH_LUA) {
        char expression[SW_NAME_MAX + 48];
        int written = snprintf(expression, sizeof(expression),
                               "hl.dsp.focus({ workspace = \"%s\" })", workspace);
        if (written < 0 || (size_t)written >= sizeof(expression)) {
            errno = EOVERFLOW;
            return -1;
        }
        return hypr_dispatch_lua(command, expression);
    }
    char *arguments[] = {(char *)command, "dispatch", "workspace", (char *)workspace, NULL};
    return hypr_dispatch_exact(arguments);
}

int sw_backend_move_window(const char *address, const char *workspace) {
    const char *command = hyprctl_command();
    if (!command || !valid_window_address(address)
        || !valid_workspace_selector(workspace)) {
        errno = EINVAL;
        return -1;
    }
    sw_hypr_dispatch_mode mode = SW_HYPR_DISPATCH_UNKNOWN;
    if (hypr_dispatch_mode(command, &mode) != 0) return -1;
    if (mode == SW_HYPR_DISPATCH_LUA) {
        char expression[SW_NAME_MAX + SW_ADDRESS_MAX + 112];
        int written = snprintf(expression, sizeof(expression),
                               "hl.dsp.window.move({ workspace = \"%s\", follow = false, "
                               "window = \"address:%s\" })", workspace, address);
        if (written < 0 || (size_t)written >= sizeof(expression)) {
            errno = EOVERFLOW;
            return -1;
        }
        return hypr_dispatch_lua(command, expression);
    }
    char selector[SW_ADDRESS_MAX + 9];
    char target[SW_NAME_MAX + SW_ADDRESS_MAX + 16];
    int selector_count = snprintf(selector, sizeof(selector), "address:%s", address);
    int target_count = snprintf(target, sizeof(target), "%s,%s", workspace, selector);
    if (selector_count < 0 || (size_t)selector_count >= sizeof(selector)
        || target_count < 0 || (size_t)target_count >= sizeof(target)) {
        errno = EOVERFLOW;
        return -1;
    }
    char *arguments[] = {(char *)command, "dispatch", "movetoworkspacesilent", target, NULL};
    return hypr_dispatch_exact(arguments);
}

int sw_backend_focus_window(const char *address) {
    const char *command = hyprctl_command();
    if (!command || !valid_window_address(address)) {
        errno = EINVAL;
        return -1;
    }
    sw_hypr_dispatch_mode mode = SW_HYPR_DISPATCH_UNKNOWN;
    if (hypr_dispatch_mode(command, &mode) != 0) return -1;
    if (mode == SW_HYPR_DISPATCH_LUA) {
        char expression[SW_ADDRESS_MAX + 56];
        int written = snprintf(expression, sizeof(expression),
                               "hl.dsp.focus({ window = \"address:%s\" })", address);
        if (written < 0 || (size_t)written >= sizeof(expression)) {
            errno = EOVERFLOW;
            return -1;
        }
        return hypr_dispatch_lua(command, expression);
    }
    char selector[SW_ADDRESS_MAX + 9];
    int written = snprintf(selector, sizeof(selector), "address:%s", address);
    if (written < 0 || (size_t)written >= sizeof(selector)) {
        errno = EOVERFLOW;
        return -1;
    }
    char *arguments[] = {(char *)command, "dispatch", "focuswindow", selector, NULL};
    return hypr_dispatch_exact(arguments);
}

int sw_backend_set_fullscreen(const char *address, bool enabled) {
    const char *command = hyprctl_command();
    if (!command || sw_backend_focus_window(address) != 0) return -1;
    sw_window_observation active;
    if (sw_backend_active_window(&active) != 0 || !active.available
        || strcmp(active.address, address) != 0) {
        errno = ESTALE;
        return -1;
    }
    sw_hypr_dispatch_mode mode = SW_HYPR_DISPATCH_UNKNOWN;
    if (hypr_dispatch_mode(command, &mode) != 0) return -1;
    if (mode == SW_HYPR_DISPATCH_LUA) {
        char expression[SW_ADDRESS_MAX + 112];
        int written = snprintf(expression, sizeof(expression),
                               "hl.dsp.window.fullscreen({ mode = \"fullscreen\", "
                               "action = \"%s\", window = \"address:%s\" })",
                               enabled ? "set" : "unset", address);
        if (written < 0 || (size_t)written >= sizeof(expression)) {
            errno = EOVERFLOW;
            return -1;
        }
        return hypr_dispatch_lua(command, expression);
    }
    const char *legacy_mode = enabled ? "0 set" : "0 unset";
    char *arguments[] = {(char *)command, "dispatch", "fullscreen",
                         (char *)legacy_mode, NULL};
    return hypr_dispatch_exact(arguments);
}

int sw_backend_reload(void) {
    const char *command = hyprctl_command();
    if (!command) {
        errno = EINVAL;
        return -1;
    }
    char *arguments[] = {(char *)command, "reload", NULL};
    return hyprctl_simple(arguments);
}

int sw_backend_verify(const char *path) {
    const char *command = hyprland_command();
    if (!command || !path || path[0] != '/') {
        errno = EINVAL;
        return -1;
    }
    char *arguments[] = {(char *)command, "--verify-config", "-c", (char *)path, NULL};
    return hyprctl_simple(arguments);
}

static int quickshell_ipc(const char *method, char **output, size_t *size) {
    const char *command = quickshell_command();
    if (!command || !method || !output || !size) {
        errno = EINVAL;
        return -1;
    }
    char *arguments[] = {(char *)command, "-c", "synapse", "ipc", "call",
                         "synapse", (char *)method, NULL};
    return sw_run_capture(arguments, output, size, 2000);
}

int sw_backend_overview(bool show) {
    char *output = NULL;
    size_t size = 0;
    if (quickshell_ipc(show ? "workspaceOverview" : "workspaceOverviewClose",
                       &output, &size) != 0) {
        free(output);
        return -1;
    }
    bool accepted = (size == 2 && memcmp(output, "ok", 2) == 0)
        || (size == 3 && memcmp(output, "ok\n", 3) == 0);
    free(output);
    if (!accepted) {
        errno = EIO;
        return -1;
    }
    return 0;
}

int sw_backend_overview_dismiss(void) {
    char *output = NULL;
    size_t size = 0;
    if (quickshell_ipc("workspaceOverviewCloseIfOpen", &output, &size) != 0) {
        free(output);
        return -1;
    }
    bool closed = (size == 6 && memcmp(output, "closed", 6) == 0)
        || (size == 7 && memcmp(output, "closed\n", 7) == 0);
    bool not_open = (size == 8 && memcmp(output, "not-open", 8) == 0)
        || (size == 9 && memcmp(output, "not-open\n", 9) == 0);
    free(output);
    if (closed) return 1;
    if (not_open) return 0;
    errno = EIO;
    return -1;
}

int sw_backend_transition(const char *direction, const char *kind, int base,
                          const char *child_id) {
    const char *command = quickshell_command();
    if (!command || (strcmp(direction, "up") != 0 && strcmp(direction, "down") != 0)
        || (strcmp(kind, "base") != 0 && strcmp(kind, "child") != 0)
        || base < 1 || base > SYNAPSE_WORKSPACES_BASE_COUNT
        || (strcmp(kind, "child") == 0 && (!child_id || !*child_id))) {
        errno = EINVAL;
        return -1;
    }
    char base_text[4];
    if (snprintf(base_text, sizeof(base_text), "%d", base) >= (int)sizeof(base_text)) {
        errno = EOVERFLOW;
        return -1;
    }
    char *arguments[] = {(char *)command, "-c", "synapse", "ipc", "call",
                         "synapse", "workspaceTransition", (char *)direction,
                         (char *)kind, base_text,
                         (char *)(child_id && *child_id ? child_id : "-"), NULL};
    char *output = NULL;
    size_t size = 0;
    if (sw_run_capture(arguments, &output, &size, 2000) != 0) {
        free(output);
        return -1;
    }
    bool accepted = (size == 2 && memcmp(output, "ok", 2) == 0)
        || (size == 3 && memcmp(output, "ok\n", 3) == 0);
    free(output);
    if (!accepted) {
        errno = EIO;
        return -1;
    }
    return 0;
}

const sw_workspace_observation *sw_backend_find(const sw_backend_snapshot *snapshot,
                                                const char *workspace) {
    if (!snapshot || !workspace) return NULL;
    for (size_t i = 0; i < snapshot->workspace_count; i++)
        if (strcmp(snapshot->workspaces[i].name, workspace) == 0) return &snapshot->workspaces[i];
    return NULL;
}
