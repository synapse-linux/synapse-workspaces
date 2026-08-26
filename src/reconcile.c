// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L

#include "workspaces_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const sw_child *dedicated_child(const sw_topology *topology) {
    if (!topology) return NULL;
    for (size_t i = 0; i < topology->child_count; i++)
        if (topology->children[i].purpose == SW_CHILD_DEDICATED_FULLSCREEN)
            return &topology->children[i];
    return NULL;
}

static bool state_file_exists(void) {
    char path[SYNAPSE_PATH_MAX];
    struct stat info;
    return sw_state_path(path, sizeof(path)) == 0 && lstat(path, &info) == 0
        && S_ISREG(info.st_mode);
}

static int restore_topology(const sw_topology *topology, bool existed) {
    if (existed) return sw_topology_save(topology);
    char path[SYNAPSE_PATH_MAX];
    if (sw_state_path(path, sizeof(path)) != 0) return -1;
    return unlink(path) == 0 || errno == ENOENT ? 0 : -1;
}

static int remove_child(sw_topology *topology, const char *id) {
    if (!topology || !id) return -1;
    size_t index = topology->child_count;
    for (size_t i = 0; i < topology->child_count; i++)
        if (strcmp(topology->children[i].id, id) == 0) {
            index = i;
            break;
        }
    if (index == topology->child_count) return -1;
    for (size_t i = index + 1; i < topology->child_count; i++)
        topology->children[i - 1] = topology->children[i];
    topology->child_count--;
    return 0;
}

static void print_result(sw_format format, bool changed, uint64_t revision,
                         int base, const char *child_id, const char *reason) {
    if (format == SW_TEXT) {
        printf("Dedicated cleanup: %s\nRevision: %" PRIu64 "\nReason: %s\n",
               changed ? "applied" : "no change", revision, reason);
        if (child_id && *child_id) printf("Child: %s\nBase: %d\n", child_id, base);
        return;
    }
    printf("{\"schema\":\"%s\",\"action\":\"reconcile-dedicated\","
           "\"changed\":%s,\"revision\":%" PRIu64,
           SYNAPSE_WORKSPACES_SCHEMA_RECONCILE, changed ? "true" : "false", revision);
    if (child_id && *child_id) {
        printf(",\"base\":%d,\"childId\":", base);
        synapse_json_string(stdout, child_id);
    }
    fputs(",\"reason\":", stdout);
    synapse_json_string(stdout, reason);
    fputs("}\n", stdout);
}

int sw_dedicated_reconcile(sw_format format, bool emit_unchanged) {
    int lock_fd = -1;
    if (sw_lock_acquire(&lock_fd) != 0) return 1;
    sw_topology topology;
    if (sw_topology_load(&topology) != 0) {
        sw_lock_release(lock_fd);
        return 1;
    }
    const sw_child *dedicated = dedicated_child(&topology);
    if (!dedicated) {
        if (emit_unchanged)
            print_result(format, false, topology.revision, 0, NULL, "no-session");
        sw_lock_release(lock_fd);
        return 0;
    }
    char child_id[SW_ID_MAX + 1];
    char workspace[SW_NAME_MAX + 1];
    int base = dedicated->base;
    snprintf(child_id, sizeof(child_id), "%s", dedicated->id);
    snprintf(workspace, sizeof(workspace), "%s", dedicated->workspace);

    sw_backend_snapshot snapshot;
    if (sw_backend_snapshot_load(&snapshot) != 0 || !snapshot.available) {
        if (emit_unchanged)
            print_result(format, false, topology.revision, base, child_id,
                         "backend-unavailable");
        sw_lock_release(lock_fd);
        return 3;
    }
    sw_window_observation owned_window;
    if (sw_backend_window_by_ref(dedicated->window_ref, &owned_window) != 0) {
        if (emit_unchanged)
            print_result(format, false, topology.revision, base, child_id,
                         "backend-unavailable");
        sw_lock_release(lock_fd);
        return 3;
    }
    const sw_workspace_observation *observed = sw_backend_find(&snapshot, workspace);
    if (owned_window.available) {
        const char *reason = strcmp(owned_window.workspace, workspace) == 0
            ? "session-active" : "owned-window-moved";
        if (emit_unchanged)
            print_result(format, false, topology.revision, base, child_id, reason);
        sw_lock_release(lock_fd);
        return strcmp(owned_window.workspace, workspace) == 0 ? 0 : 4;
    }
    if (observed && observed->windows > 0) {
        if (emit_unchanged)
            print_result(format, false, topology.revision, base, child_id,
                         "foreign-occupancy");
        sw_lock_release(lock_fd);
        return 4;
    }
    if (strcmp(snapshot.current_name, workspace) == 0) {
        char target[8];
        snprintf(target, sizeof(target), "%d", base);
        if (sw_backend_dispatch_workspace(target) != 0) {
            if (emit_unchanged)
                print_result(format, false, topology.revision, base, child_id,
                             "parent-activation-failed");
            sw_lock_release(lock_fd);
            return 1;
        }
    }
    if (sw_backend_snapshot_load(&snapshot) != 0 || !snapshot.available
        || sw_backend_window_by_ref(dedicated->window_ref, &owned_window) != 0) {
        if (emit_unchanged)
            print_result(format, false, topology.revision, base, child_id,
                         "backend-unavailable");
        sw_lock_release(lock_fd);
        return 3;
    }
    if (owned_window.available) {
        const char *owned_reason = strcmp(owned_window.workspace, workspace) == 0
            ? "session-active" : "owned-window-moved";
        if (emit_unchanged)
            print_result(format, false, topology.revision, base, child_id, owned_reason);
        sw_lock_release(lock_fd);
        return strcmp(owned_window.workspace, workspace) == 0 ? 0 : 4;
    }
    observed = sw_backend_find(&snapshot, workspace);
    if (strcmp(snapshot.current_name, workspace) == 0
        || (observed && observed->windows != 0)) {
        if (emit_unchanged)
            print_result(format, false, topology.revision, base, child_id,
                         "child-not-empty-or-inactive");
        sw_lock_release(lock_fd);
        return 4;
    }

    bool old_existed = state_file_exists();
    sw_topology old = topology;
    sw_topology desired = topology;
    if (remove_child(&desired, child_id) != 0) {
        sw_lock_release(lock_fd);
        return 4;
    }
    desired.revision++;
    char reason[SW_REASON_MAX + 1] = "";
    bool reload = getenv("HYPRLAND_INSTANCE_SIGNATURE") != NULL;
    if (sw_topology_save(&desired) != 0
        || sw_config_apply(&desired, reload, reason, sizeof(reason)) != 0) {
        (void)restore_topology(&old, old_existed);
        (void)sw_config_apply(&old, reload, reason, sizeof(reason));
        if (emit_unchanged)
            print_result(format, false, old.revision, base, child_id,
                         "cleanup-rollback");
        sw_lock_release(lock_fd);
        return 1;
    }
    print_result(format, true, desired.revision, base, child_id, "window-closed");
    sw_lock_release(lock_fd);
    return 0;
}
