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

typedef struct {
    char id[SW_ID_MAX + 1];
    char workspace[SW_NAME_MAX + 1];
    char window_ref[SW_WINDOW_REF_MAX + 1];
    int base;
} cleanup_candidate;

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

static void copy_candidate(cleanup_candidate *target, const sw_child *child) {
    memset(target, 0, sizeof(*target));
    snprintf(target->id, sizeof(target->id), "%s", child->id);
    snprintf(target->workspace, sizeof(target->workspace), "%s", child->workspace);
    snprintf(target->window_ref, sizeof(target->window_ref), "%s", child->window_ref);
    target->base = child->base;
}

static void print_result(sw_format format, bool changed, uint64_t revision,
                         int base, const char *child_id, const char *reason,
                         size_t session_count, size_t cleaned_count) {
    if (format == SW_TEXT) {
        printf("Dedicated cleanup: %s\nRevision: %" PRIu64 "\nReason: %s\n",
               changed ? "applied" : "no change", revision, reason);
        if (child_id && *child_id) printf("Child: %s\nBase: %d\n", child_id, base);
        if (session_count > 1 || cleaned_count > 1)
            printf("Sessions inspected: %zu\nSessions cleaned: %zu\n",
                   session_count, cleaned_count);
        return;
    }
    printf("{\"schema\":\"%s\",\"action\":\"reconcile-dedicated\","
           "\"changed\":%s,\"revision\":%" PRIu64,
           SYNAPSE_WORKSPACES_SCHEMA_RECONCILE, changed ? "true" : "false", revision);
    if (child_id && *child_id) {
        printf(",\"base\":%d,\"childId\":", base);
        synapse_json_string(stdout, child_id);
    }
    if (session_count > 1 || cleaned_count > 1)
        printf(",\"sessionCount\":%zu,\"cleanedCount\":%zu",
               session_count, cleaned_count);
    fputs(",\"reason\":", stdout);
    synapse_json_string(stdout, reason);
    fputs("}\n", stdout);
}

static size_t dedicated_count(const sw_topology *topology) {
    size_t count = 0;
    for (size_t i = 0; i < topology->child_count; i++)
        if (topology->children[i].purpose == SW_CHILD_DEDICATED_FULLSCREEN)
            count++;
    return count;
}

int sw_dedicated_reconcile(sw_format format, bool emit_unchanged) {
    int lock_fd = -1;
    if (sw_lock_acquire(&lock_fd) != 0) return 1;
    sw_topology topology;
    if (sw_topology_load(&topology) != 0) {
        sw_lock_release(lock_fd);
        return 1;
    }
    size_t session_count = dedicated_count(&topology);
    if (session_count == 0) {
        if (emit_unchanged)
            print_result(format, false, topology.revision, 0, NULL, "no-session", 0, 0);
        sw_lock_release(lock_fd);
        return 0;
    }

    sw_backend_snapshot snapshot;
    if (sw_backend_snapshot_load(&snapshot) != 0 || !snapshot.available) {
        if (emit_unchanged)
            print_result(format, false, topology.revision, 0, NULL,
                         "backend-unavailable", session_count, 0);
        sw_lock_release(lock_fd);
        return 3;
    }

    cleanup_candidate candidates[SYNAPSE_WORKSPACES_MAX_CHILDREN];
    size_t candidate_count = 0;
    bool saw_active = false;
    bool saw_moved = false;
    bool saw_foreign = false;
    cleanup_candidate first_issue = {0};
    const char *issue_reason = NULL;
    for (size_t i = 0; i < topology.child_count; i++) {
        const sw_child *child = &topology.children[i];
        if (child->purpose != SW_CHILD_DEDICATED_FULLSCREEN) continue;
        sw_window_observation owned_window;
        if (sw_backend_window_by_ref(child->window_ref, &owned_window) != 0) {
            if (emit_unchanged)
                print_result(format, false, topology.revision, child->base, child->id,
                             "backend-unavailable", session_count, 0);
            sw_lock_release(lock_fd);
            return 3;
        }
        const sw_workspace_observation *observed =
            sw_backend_find(&snapshot, child->workspace);
        if (owned_window.available) {
            bool in_owned_child = strcmp(owned_window.workspace, child->workspace) == 0;
            saw_active = saw_active || in_owned_child;
            saw_moved = saw_moved || !in_owned_child;
            if (!issue_reason || (!in_owned_child && strcmp(issue_reason, "session-active") == 0)) {
                copy_candidate(&first_issue, child);
                issue_reason = in_owned_child ? "session-active" : "owned-window-moved";
            }
            continue;
        }
        if (observed && observed->windows > 0) {
            saw_foreign = true;
            if (!issue_reason || strcmp(issue_reason, "session-active") == 0) {
                copy_candidate(&first_issue, child);
                issue_reason = "foreign-occupancy";
            }
            continue;
        }
        copy_candidate(&candidates[candidate_count++], child);
    }

    for (size_t i = 0; i < candidate_count; i++) {
        if (strcmp(snapshot.current_name, candidates[i].workspace) != 0) continue;
        char target[8];
        snprintf(target, sizeof(target), "%d", candidates[i].base);
        if (sw_backend_dispatch_workspace(target) != 0) {
            if (emit_unchanged)
                print_result(format, false, topology.revision, candidates[i].base,
                             candidates[i].id, "parent-activation-failed",
                             session_count, 0);
            sw_lock_release(lock_fd);
            return 1;
        }
        break;
    }

    if (candidate_count > 0
        && (sw_backend_snapshot_load(&snapshot) != 0 || !snapshot.available)) {
        if (emit_unchanged)
            print_result(format, false, topology.revision, 0, NULL,
                         "backend-unavailable", session_count, 0);
        sw_lock_release(lock_fd);
        return 3;
    }

    cleanup_candidate safe[SYNAPSE_WORKSPACES_MAX_CHILDREN];
    size_t safe_count = 0;
    for (size_t i = 0; i < candidate_count; i++) {
        sw_window_observation owned_window;
        if (sw_backend_window_by_ref(candidates[i].window_ref, &owned_window) != 0) {
            if (emit_unchanged)
                print_result(format, false, topology.revision, candidates[i].base,
                             candidates[i].id, "backend-unavailable",
                             session_count, 0);
            sw_lock_release(lock_fd);
            return 3;
        }
        const sw_workspace_observation *observed =
            sw_backend_find(&snapshot, candidates[i].workspace);
        if (owned_window.available) {
            bool in_owned_child = strcmp(owned_window.workspace,
                                         candidates[i].workspace) == 0;
            saw_active = saw_active || in_owned_child;
            saw_moved = saw_moved || !in_owned_child;
            if (!issue_reason || (!in_owned_child && strcmp(issue_reason, "session-active") == 0)) {
                first_issue = candidates[i];
                issue_reason = in_owned_child ? "session-active" : "owned-window-moved";
            }
            continue;
        }
        if (strcmp(snapshot.current_name, candidates[i].workspace) == 0
            || (observed && observed->windows != 0)) {
            saw_foreign = true;
            if (!issue_reason || strcmp(issue_reason, "session-active") == 0) {
                first_issue = candidates[i];
                issue_reason = "foreign-occupancy";
            }
            continue;
        }
        safe[safe_count++] = candidates[i];
    }

    if (safe_count == 0) {
        const char *reason = issue_reason ? issue_reason
            : saw_moved ? "owned-window-moved"
            : saw_foreign ? "foreign-occupancy"
            : saw_active ? "session-active" : "session-active";
        if (emit_unchanged)
            print_result(format, false, topology.revision, first_issue.base,
                         first_issue.id[0] ? first_issue.id : NULL, reason,
                         session_count, 0);
        sw_lock_release(lock_fd);
        return saw_moved || saw_foreign ? 4 : 0;
    }

    bool old_existed = state_file_exists();
    sw_topology old = topology;
    sw_topology desired = topology;
    for (size_t i = 0; i < safe_count; i++)
        if (remove_child(&desired, safe[i].id) != 0) {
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
            print_result(format, false, old.revision,
                         safe_count == 1 ? safe[0].base : 0,
                         safe_count == 1 ? safe[0].id : NULL,
                         "cleanup-rollback", session_count, 0);
        sw_lock_release(lock_fd);
        return 1;
    }
    print_result(format, true, desired.revision,
                 safe_count == 1 ? safe[0].base : 0,
                 safe_count == 1 ? safe[0].id : NULL,
                 "window-closed", session_count, safe_count);
    sw_lock_release(lock_fd);
    return 0;
}
