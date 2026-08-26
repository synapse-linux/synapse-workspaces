// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef SYNAPSE_WORKSPACES_INTERNAL_H
#define SYNAPSE_WORKSPACES_INTERNAL_H

#include <synapse/workspaces.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <synapse/core.h>

#define SW_ID_MAX 31
#define SW_NAME_MAX 79
#define SW_REASON_MAX 159
#define SW_TOKEN_MAX 127
#define SW_OBS_MAX 64
#define SW_ADDRESS_MAX 31
#define SW_STABLE_ID_MAX 79
#define SW_WINDOW_REF_MAX 31
#define SW_CAPTURE_MAX (256U * 1024U)

typedef enum { SW_TEXT = 0, SW_JSON = 1 } sw_format;
typedef enum { SW_EPHEMERAL = 0, SW_PERSISTENT = 1 } sw_lifetime;
typedef enum { SW_CHILD_GENERAL = 0, SW_CHILD_DEDICATED_FULLSCREEN = 1 } sw_child_purpose;
typedef enum { SW_DEDICATED_NONE = 0, SW_DEDICATED_ENTER = 1, SW_DEDICATED_EXIT = 2 } sw_dedicated_operation;

typedef struct {
    char id[SW_ID_MAX + 1];
    char workspace[SW_NAME_MAX + 1];
    int base;
    unsigned ordinal;
    sw_lifetime lifetime;
    sw_child_purpose purpose;
    char window_ref[SW_WINDOW_REF_MAX + 1];
} sw_child;

typedef struct {
    uint64_t revision;
    unsigned next_ordinal;
    size_t child_count;
    sw_child children[SYNAPSE_WORKSPACES_MAX_CHILDREN];
} sw_topology;

typedef struct {
    int id;
    char name[SW_NAME_MAX + 1];
    int windows;
} sw_workspace_observation;

typedef struct {
    bool available;
    int current_id;
    char current_name[SW_NAME_MAX + 1];
    size_t workspace_count;
    sw_workspace_observation workspaces[SW_OBS_MAX];
} sw_backend_snapshot;

typedef struct {
    bool available;
    bool mapped;
    bool hidden;
    bool pinned;
    int workspace_id;
    char workspace[SW_NAME_MAX + 1];
    char address[SW_ADDRESS_MAX + 1];
    char stable_id[SW_STABLE_ID_MAX + 1];
    int64_t pid;
    int fullscreen;
    int fullscreen_client;
    char ref[SW_WINDOW_REF_MAX + 1];
} sw_window_observation;

typedef enum {
    SW_PLAN_ENSURE_BASES,
    SW_PLAN_CREATE_CHILD,
    SW_PLAN_REMOVE_CHILD,
    SW_PLAN_DEDICATED_FULLSCREEN
} sw_plan_action;

typedef struct {
    sw_plan_action action;
    bool ready;
    bool changed;
    uint64_t revision;
    int base;
    sw_lifetime lifetime;
    char child_id[SW_ID_MAX + 1];
    char workspace[SW_NAME_MAX + 1];
    sw_dedicated_operation dedicated_operation;
    char window_ref[SW_WINDOW_REF_MAX + 1];
    char confirmation[SW_TOKEN_MAX + 1];
    char reason[SW_REASON_MAX + 1];
} sw_plan;

int sw_state_path(char *buffer, size_t size);
int sw_config_path(char *buffer, size_t size);
int sw_lock_acquire(int *fd_out);
void sw_lock_release(int fd);
int sw_topology_load(sw_topology *topology);
int sw_topology_save(const sw_topology *topology);
int sw_topology_render(const sw_topology *topology, char **data_out, size_t *size_out);
int sw_config_render(const sw_topology *topology, char **data_out, size_t *size_out);
int sw_config_matches(const sw_topology *topology, bool *matches_out);
int sw_config_apply(const sw_topology *topology, bool reload, char *reason, size_t reason_size);
const sw_child *sw_find_child(const sw_topology *topology, const char *id);
sw_child *sw_find_child_mut(sw_topology *topology, const char *id);
size_t sw_children_for_base(const sw_topology *topology, int base);
int sw_make_child(const sw_topology *topology, int base, sw_lifetime lifetime, sw_child *child);

int sw_backend_snapshot_load(sw_backend_snapshot *snapshot);
int sw_backend_active_window(sw_window_observation *window);
int sw_backend_window_by_ref(const char *window_ref, sw_window_observation *window);
int sw_backend_dispatch_workspace(const char *workspace);
int sw_backend_move_window(const char *address, const char *workspace);
int sw_backend_focus_window(const char *address);
int sw_backend_set_fullscreen(const char *address, bool enabled);
int sw_backend_reload(void);
int sw_backend_verify(const char *path);
int sw_backend_overview(bool show);
int sw_backend_overview_dismiss(void);
int sw_backend_transition(const char *direction, const char *kind, int base,
                          const char *child_id);
int sw_dedicated_reconcile(sw_format format, bool emit_unchanged);
int sw_watch_run(sw_format format, bool once);
int sw_watch_status(bool *running);
const sw_workspace_observation *sw_backend_find(const sw_backend_snapshot *snapshot,
                                                const char *workspace);
int sw_run_capture(char *const argv[], char **output, size_t *size_out, int timeout_ms);

const char *sw_action_name(sw_plan_action action);
const char *sw_lifetime_name(sw_lifetime lifetime);
const char *sw_child_purpose_name(sw_child_purpose purpose);
const char *sw_dedicated_operation_name(sw_dedicated_operation operation);
void sw_plan_build_ensure(const sw_topology *topology, sw_plan *plan);
void sw_plan_build_create(const sw_topology *topology, int base, sw_lifetime lifetime,
                          sw_plan *plan);
void sw_plan_build_remove(const sw_topology *topology, const sw_backend_snapshot *snapshot,
                          const char *id, sw_plan *plan);
void sw_plan_build_dedicated(const sw_topology *topology,
                             const sw_backend_snapshot *snapshot,
                             const sw_window_observation *window,
                             sw_plan *plan);

#endif
