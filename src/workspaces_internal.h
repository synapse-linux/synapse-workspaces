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
#define SW_CAPTURE_MAX (256U * 1024U)

typedef enum { SW_TEXT = 0, SW_JSON = 1 } sw_format;
typedef enum { SW_EPHEMERAL = 0, SW_PERSISTENT = 1 } sw_lifetime;

typedef struct {
    char id[SW_ID_MAX + 1];
    char workspace[SW_NAME_MAX + 1];
    int base;
    unsigned ordinal;
    sw_lifetime lifetime;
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

typedef enum {
    SW_PLAN_ENSURE_BASES,
    SW_PLAN_CREATE_CHILD,
    SW_PLAN_REMOVE_CHILD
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
int sw_backend_dispatch_workspace(const char *workspace);
int sw_backend_reload(void);
int sw_backend_verify(const char *path);
int sw_backend_overview(bool show);
int sw_backend_overview_dismiss(void);
int sw_backend_transition(const char *direction, const char *kind, int base,
                          const char *child_id);
const sw_workspace_observation *sw_backend_find(const sw_backend_snapshot *snapshot,
                                                const char *workspace);
int sw_run_capture(char *const argv[], char **output, size_t *size_out, int timeout_ms);

const char *sw_action_name(sw_plan_action action);
const char *sw_lifetime_name(sw_lifetime lifetime);
void sw_plan_build_ensure(const sw_topology *topology, sw_plan *plan);
void sw_plan_build_create(const sw_topology *topology, int base, sw_lifetime lifetime,
                          sw_plan *plan);
void sw_plan_build_remove(const sw_topology *topology, const sw_backend_snapshot *snapshot,
                          const char *id, sw_plan *plan);

#endif
