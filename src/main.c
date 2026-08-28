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

const char *sw_action_name(sw_plan_action action) {
    switch (action) {
    case SW_PLAN_ENSURE_BASES: return "ensure-bases";
    case SW_PLAN_CREATE_CHILD: return "create-child";
    case SW_PLAN_REMOVE_CHILD: return "remove-child";
    case SW_PLAN_DEDICATED_FULLSCREEN: return "dedicated-fullscreen";
    }
    return "unknown";
}

const char *sw_lifetime_name(sw_lifetime lifetime) {
    return lifetime == SW_PERSISTENT ? "persistent" : "ephemeral";
}

const char *sw_child_purpose_name(sw_child_purpose purpose) {
    return purpose == SW_CHILD_DEDICATED_FULLSCREEN
        ? "dedicated-fullscreen" : "general";
}

const char *sw_dedicated_operation_name(sw_dedicated_operation operation) {
    if (operation == SW_DEDICATED_ENTER) return "enter";
    if (operation == SW_DEDICATED_EXIT) return "exit";
    return "none";
}

void sw_plan_build_ensure(const sw_topology *topology, sw_plan *plan) {
    memset(plan, 0, sizeof(*plan));
    plan->action = SW_PLAN_ENSURE_BASES;
    plan->revision = topology->revision;
    bool matches = false;
    if (sw_config_matches(topology, &matches) != 0) {
        snprintf(plan->reason, sizeof(plan->reason), "cannot inspect managed configuration");
        return;
    }
    plan->ready = true;
    plan->changed = !matches;
    snprintf(plan->confirmation, sizeof(plan->confirmation), "ensure-bases:r%" PRIu64,
             topology->revision);
}

void sw_plan_build_create(const sw_topology *topology, int base, sw_lifetime lifetime,
                          sw_plan *plan) {
    memset(plan, 0, sizeof(*plan));
    plan->action = SW_PLAN_CREATE_CHILD;
    plan->revision = topology->revision;
    plan->base = base;
    plan->lifetime = lifetime;
    sw_child child;
    if (sw_make_child(topology, base, lifetime, &child) != 0) {
        snprintf(plan->reason, sizeof(plan->reason), "base or child limit is invalid");
        return;
    }
    plan->ready = true;
    plan->changed = true;
    snprintf(plan->child_id, sizeof(plan->child_id), "%s", child.id);
    snprintf(plan->workspace, sizeof(plan->workspace), "%s", child.workspace);
    snprintf(plan->confirmation, sizeof(plan->confirmation),
             "create-child:b%d:%s:r%" PRIu64, base, sw_lifetime_name(lifetime),
             topology->revision);
}

void sw_plan_build_remove(const sw_topology *topology, const sw_backend_snapshot *snapshot,
                          const char *id, sw_plan *plan) {
    memset(plan, 0, sizeof(*plan));
    plan->action = SW_PLAN_REMOVE_CHILD;
    plan->revision = topology->revision;
    const sw_child *child = sw_find_child(topology, id);
    if (!child) {
        snprintf(plan->reason, sizeof(plan->reason), "unknown child id");
        return;
    }
    plan->base = child->base;
    plan->lifetime = child->lifetime;
    snprintf(plan->child_id, sizeof(plan->child_id), "%s", child->id);
    snprintf(plan->workspace, sizeof(plan->workspace), "%s", child->workspace);
    if (!snapshot || !snapshot->available) {
        snprintf(plan->reason, sizeof(plan->reason), "Hyprland state is unavailable");
        return;
    }
    const sw_workspace_observation *observation = sw_backend_find(snapshot, child->workspace);
    if (observation && observation->windows != 0) {
        snprintf(plan->reason, sizeof(plan->reason), "child workspace is not empty");
        return;
    }
    if (strcmp(snapshot->current_name, child->workspace) == 0) {
        snprintf(plan->reason, sizeof(plan->reason), "active child cannot be removed");
        return;
    }
    plan->ready = true;
    plan->changed = true;
    snprintf(plan->confirmation, sizeof(plan->confirmation), "remove-child:%s:r%" PRIu64,
             child->id, topology->revision);
}

void sw_plan_build_dedicated(const sw_topology *topology,
                             const sw_backend_snapshot *snapshot,
                             const sw_window_observation *window,
                             sw_plan *plan) {
    memset(plan, 0, sizeof(*plan));
    plan->action = SW_PLAN_DEDICATED_FULLSCREEN;
    plan->revision = topology->revision;
    plan->lifetime = SW_EPHEMERAL;
    if (!snapshot || !snapshot->available || !window || !window->available) {
        snprintf(plan->reason, sizeof(plan->reason), "active normal window is unavailable");
        return;
    }
    const sw_child *current_child = NULL;
    for (size_t i = 0; i < topology->child_count; i++)
        if (strcmp(topology->children[i].workspace, snapshot->current_name) == 0) {
            current_child = &topology->children[i];
            break;
        }

    if (current_child && current_child->purpose == SW_CHILD_DEDICATED_FULLSCREEN) {
        const sw_workspace_observation *child_observation =
            sw_backend_find(snapshot, current_child->workspace);
        if (!child_observation || child_observation->windows != 1
            || !window->mapped || window->hidden || window->pinned
            || strcmp(window->workspace, current_child->workspace) != 0
            || strcmp(window->ref, current_child->window_ref) != 0
            || window->fullscreen != 2) {
            snprintf(plan->reason, sizeof(plan->reason),
                     "dedicated window state changed");
            return;
        }
        plan->dedicated_operation = SW_DEDICATED_EXIT;
        plan->base = current_child->base;
        snprintf(plan->child_id, sizeof(plan->child_id), "%s", current_child->id);
        snprintf(plan->workspace, sizeof(plan->workspace), "%s", current_child->workspace);
        snprintf(plan->window_ref, sizeof(plan->window_ref), "%s", window->ref);
        plan->ready = true;
        plan->changed = true;
        snprintf(plan->confirmation, sizeof(plan->confirmation),
                 "dedicated-fullscreen:exit:%s:%s:r%" PRIu64,
                 plan->window_ref, plan->child_id, topology->revision);
        return;
    }

    if (current_child || snapshot->current_id < 1
        || snapshot->current_id > SYNAPSE_WORKSPACES_BASE_COUNT) {
        snprintf(plan->reason, sizeof(plan->reason),
                 "dedicated fullscreen is available only from a base or its owned child");
        return;
    }
    if (!window->mapped || window->hidden || window->pinned
        || window->workspace_id != snapshot->current_id
        || strcmp(window->workspace, snapshot->current_name) != 0
        || window->fullscreen != 0 || window->fullscreen_client != 0) {
        snprintf(plan->reason, sizeof(plan->reason),
                 "active window is not eligible for dedicated fullscreen");
        return;
    }
    for (size_t i = 0; i < topology->child_count; i++)
        if (topology->children[i].purpose == SW_CHILD_DEDICATED_FULLSCREEN
            && strcmp(topology->children[i].window_ref, window->ref) == 0) {
            snprintf(plan->reason, sizeof(plan->reason),
                     "active window already has an owned dedicated child");
            return;
        }
    sw_child child;
    if (sw_make_child(topology, snapshot->current_id, SW_EPHEMERAL, &child) != 0) {
        snprintf(plan->reason, sizeof(plan->reason), "child limit is invalid");
        return;
    }
    plan->dedicated_operation = SW_DEDICATED_ENTER;
    plan->base = snapshot->current_id;
    snprintf(plan->child_id, sizeof(plan->child_id), "%s", child.id);
    snprintf(plan->workspace, sizeof(plan->workspace), "%s", child.workspace);
    snprintf(plan->window_ref, sizeof(plan->window_ref), "%s", window->ref);
    plan->ready = true;
    plan->changed = true;
    snprintf(plan->confirmation, sizeof(plan->confirmation),
             "dedicated-fullscreen:enter:%s:%s:r%" PRIu64,
             plan->window_ref, plan->child_id, topology->revision);
}

static void usage(FILE *out) {
    fputs("Usage:\n"
          "  synapse-workspaces status [--format text|json]\n"
          "  synapse-workspaces plan ensure-bases [--format text|json]\n"
          "  synapse-workspaces apply ensure-bases --revision N --confirm TOKEN [--format text|json]\n"
          "  synapse-workspaces plan create-child --base 1..4 --lifetime ephemeral|persistent [--format text|json]\n"
          "  synapse-workspaces apply create-child --base 1..4 --lifetime ephemeral|persistent --revision N --confirm TOKEN [--format text|json]\n"
          "  synapse-workspaces plan remove-child --id ID [--format text|json]\n"
          "  synapse-workspaces apply remove-child --id ID --revision N --confirm TOKEN [--format text|json]\n"
          "  synapse-workspaces plan dedicated-fullscreen [--format text|json]\n"
          "  synapse-workspaces apply dedicated-fullscreen --window-ref REF --revision N --confirm TOKEN [--format text|json]\n"
          "  synapse-workspaces reconcile [--format text|json]\n"
          "  synapse-workspaces watch [--once] [--format text|json]\n"
          "  synapse-workspaces activate base:1..4|CHILD_ID [--format text|json]\n"
          "  synapse-workspaces navigate up|down [--format text|json]\n"
          "  synapse-workspaces overview show|hide|dismiss [--format text|json]\n"
          "  synapse-workspaces --version\n", out);
}

static const sw_workspace_observation *find_base_observation(const sw_backend_snapshot *snapshot,
                                                             int base) {
    char name[16];
    snprintf(name, sizeof(name), "%d", base);
    return sw_backend_find(snapshot, name);
}

static bool state_file_exists(void) {
    char path[SYNAPSE_PATH_MAX];
    struct stat info;
    return sw_state_path(path, sizeof(path)) == 0 && lstat(path, &info) == 0
        && S_ISREG(info.st_mode);
}

static int restore_topology(const sw_topology *old, bool existed) {
    if (existed) return sw_topology_save(old);
    char path[SYNAPSE_PATH_MAX];
    if (sw_state_path(path, sizeof(path)) != 0) return -1;
    return unlink(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void print_current_json(const sw_topology *topology,
                               const sw_backend_snapshot *snapshot) {
    fputs("{\"kind\":", stdout);
    const sw_child *current_child = NULL;
    for (size_t i = 0; i < topology->child_count; i++)
        if (strcmp(topology->children[i].workspace, snapshot->current_name) == 0)
            current_child = &topology->children[i];
    if (!snapshot->available) {
        synapse_json_string(stdout, "unavailable");
    } else if (snapshot->current_id >= 1
               && snapshot->current_id <= SYNAPSE_WORKSPACES_BASE_COUNT) {
        synapse_json_string(stdout, "base");
        printf(",\"base\":%d", snapshot->current_id);
    } else if (current_child) {
        synapse_json_string(stdout, "child");
        printf(",\"base\":%d,\"childId\":", current_child->base);
        synapse_json_string(stdout, current_child->id);
    } else {
        synapse_json_string(stdout, "unknown");
    }
    fputc('}', stdout);
}

static void print_status(const sw_topology *topology, const sw_backend_snapshot *snapshot,
                         sw_format format) {
    bool config_matches = false;
    bool watcher_running = false;
    size_t dedicated_count = 0;
    for (size_t i = 0; i < topology->child_count; i++)
        if (topology->children[i].purpose == SW_CHILD_DEDICATED_FULLSCREEN)
            dedicated_count++;
    if (sw_config_matches(topology, &config_matches) != 0) config_matches = false;
    if (sw_watch_status(&watcher_running) != 0) watcher_running = false;
    if (format == SW_TEXT) {
        printf("Synapse workspaces revision: %" PRIu64 "\n", topology->revision);
        printf("Backend Hyprland: %s\n", snapshot->available ? "available" : "unavailable");
        printf("Close watcher: %s\n", watcher_running ? "running" : "stopped");
        if (snapshot->available)
            printf("Current workspace: %s\n", snapshot->current_name[0]
                   ? snapshot->current_name : "unknown");
        printf("Managed base configuration: %s\n", config_matches ? "yes" : "no");
        printf("Dedicated fullscreen sessions: %zu\n", dedicated_count);
        for (int base = 1; base <= SYNAPSE_WORKSPACES_BASE_COUNT; base++) {
            const sw_workspace_observation *observation = find_base_observation(snapshot, base);
            printf("Base %d: present=%s windows=%d children=%zu\n", base,
                   observation ? "yes" : "no", observation ? observation->windows : 0,
                   sw_children_for_base(topology, base));
        }
        for (size_t i = 0; i < topology->child_count; i++)
            printf("  %s base=%d lifetime=%s purpose=%s\n", topology->children[i].id,
                   topology->children[i].base, sw_lifetime_name(topology->children[i].lifetime),
                   sw_child_purpose_name(topology->children[i].purpose));
        return;
    }
    printf("{\"schema\":\"%s\",\"revision\":%" PRIu64
           ",\"backendAvailable\":%s,\"watcherRunning\":%s,\"configManaged\":%s,"
           "\"baseCount\":4,\"current\":",
           SYNAPSE_WORKSPACES_SCHEMA_STATUS, topology->revision,
           snapshot->available ? "true" : "false", watcher_running ? "true" : "false",
           config_matches ? "true" : "false");
    print_current_json(topology, snapshot);
    fputs(",\"bases\":[", stdout);
    for (int base = 1; base <= SYNAPSE_WORKSPACES_BASE_COUNT; base++) {
        if (base > 1) fputc(',', stdout);
        const sw_workspace_observation *observation = find_base_observation(snapshot, base);
        printf("{\"id\":%d,\"workspace\":\"%d\",\"present\":%s,\"windows\":%d,\"children\":[",
               base, base, observation ? "true" : "false", observation ? observation->windows : 0);
        bool first = true;
        for (size_t i = 0; i < topology->child_count; i++) {
            const sw_child *child = &topology->children[i];
            if (child->base != base) continue;
            if (!first) fputc(',', stdout);
            first = false;
            const sw_workspace_observation *child_observation = sw_backend_find(snapshot, child->workspace);
            fputs("{\"id\":", stdout); synapse_json_string(stdout, child->id);
            fputs(",\"workspace\":", stdout); synapse_json_string(stdout, child->workspace);
            fputs(",\"lifetime\":", stdout); synapse_json_string(stdout, sw_lifetime_name(child->lifetime));
            fputs(",\"purpose\":", stdout); synapse_json_string(stdout, sw_child_purpose_name(child->purpose));
            printf(",\"present\":%s,\"windows\":%d}", child_observation ? "true" : "false",
                   child_observation ? child_observation->windows : 0);
        }
        fputs("]}", stdout);
    }
    printf("],\"childCount\":%zu,\"dedicatedFullscreen\":", topology->child_count);
    const sw_child *only_dedicated = NULL;
    if (dedicated_count == 1)
        for (size_t i = 0; i < topology->child_count; i++)
            if (topology->children[i].purpose == SW_CHILD_DEDICATED_FULLSCREEN) {
                only_dedicated = &topology->children[i];
                break;
            }
    if (only_dedicated) {
        printf("{\"active\":true,\"base\":%d,\"childId\":", only_dedicated->base);
        synapse_json_string(stdout, only_dedicated->id);
        fputc('}', stdout);
    } else if (dedicated_count > 1) {
        printf("{\"active\":true,\"count\":%zu}", dedicated_count);
    } else fputs("{\"active\":false}", stdout);
    fputs(",\"dedicatedFullscreens\":[", stdout);
    bool first_dedicated = true;
    for (size_t i = 0; i < topology->child_count; i++) {
        const sw_child *child = &topology->children[i];
        if (child->purpose != SW_CHILD_DEDICATED_FULLSCREEN) continue;
        if (!first_dedicated) fputc(',', stdout);
        first_dedicated = false;
        printf("{\"base\":%d,\"childId\":", child->base);
        synapse_json_string(stdout, child->id);
        fputc('}', stdout);
    }
    printf("],\"limits\":{\"bases\":4,\"childrenTotal\":%d,\"childrenPerBase\":%d}}\n",
           SYNAPSE_WORKSPACES_MAX_CHILDREN, SYNAPSE_WORKSPACES_MAX_CHILDREN_PER_BASE);
}

static void print_plan(const sw_plan *plan, sw_format format) {
    if (format == SW_TEXT) {
        printf("Action: %s\nReady: %s\nChanged: %s\nRevision: %" PRIu64 "\n",
               sw_action_name(plan->action), plan->ready ? "yes" : "no",
               plan->changed ? "yes" : "no", plan->revision);
        if (plan->base) printf("Base: %d\n", plan->base);
        if (plan->child_id[0]) printf("Child: %s\n", plan->child_id);
        if (plan->workspace[0]) printf("Workspace: %s\n", plan->workspace);
        if (plan->dedicated_operation != SW_DEDICATED_NONE)
            printf("Operation: %s\nWindow reference: %s\n",
                   sw_dedicated_operation_name(plan->dedicated_operation), plan->window_ref);
        if (plan->confirmation[0]) printf("Confirmation: %s\n", plan->confirmation);
        if (plan->reason[0]) printf("Reason: %s\n", plan->reason);
        return;
    }
    printf("{\"schema\":\"%s\",\"action\":", SYNAPSE_WORKSPACES_SCHEMA_PLAN);
    synapse_json_string(stdout, sw_action_name(plan->action));
    printf(",\"ready\":%s,\"changed\":%s,\"expectedRevision\":%" PRIu64,
           plan->ready ? "true" : "false", plan->changed ? "true" : "false",
           plan->revision);
    if (plan->base) printf(",\"base\":%d", plan->base);
    if (plan->child_id[0]) { fputs(",\"childId\":", stdout); synapse_json_string(stdout, plan->child_id); }
    if (plan->workspace[0]) { fputs(",\"workspace\":", stdout); synapse_json_string(stdout, plan->workspace); }
    if (plan->action == SW_PLAN_CREATE_CHILD || plan->action == SW_PLAN_REMOVE_CHILD
        || plan->action == SW_PLAN_DEDICATED_FULLSCREEN) {
        fputs(",\"lifetime\":", stdout); synapse_json_string(stdout, sw_lifetime_name(plan->lifetime));
    }
    if (plan->action == SW_PLAN_DEDICATED_FULLSCREEN) {
        fputs(",\"operation\":", stdout);
        synapse_json_string(stdout, sw_dedicated_operation_name(plan->dedicated_operation));
        fputs(",\"windowRef\":", stdout); synapse_json_string(stdout, plan->window_ref);
        printf(",\"source\":\"base:%d\",\"target\":", plan->base);
        if (plan->dedicated_operation == SW_DEDICATED_ENTER)
            synapse_json_string(stdout, plan->child_id);
        else {
            char base_target[16];
            snprintf(base_target, sizeof(base_target), "base:%d", plan->base);
            synapse_json_string(stdout, base_target);
        }
    }
    fputs(",\"effects\":[", stdout);
    if (plan->action == SW_PLAN_ENSURE_BASES)
        fputs("\"persist bases 1-4\",\"disable gesture-created bases\"", stdout);
    else if (plan->action == SW_PLAN_CREATE_CHILD)
        fputs("\"record child topology\",\"activate child workspace\"", stdout);
    else if (plan->action == SW_PLAN_REMOVE_CHILD)
        fputs("\"remove empty child topology\"", stdout);
    else if (plan->dedicated_operation == SW_DEDICATED_ENTER)
        fputs("\"create ephemeral child\",\"move active window\",\"activate child\","
              "\"set fullscreen\",\"arm owned close cleanup\"", stdout);
    else
        fputs("\"unset fullscreen\",\"restore window to base\",\"remove empty child\"", stdout);
    fputs("],\"confirmation\":", stdout); synapse_json_string(stdout, plan->confirmation);
    if (plan->reason[0]) { fputs(",\"reason\":", stdout); synapse_json_string(stdout, plan->reason); }
    fputs("}\n", stdout);
}

static void print_apply_detail(const sw_plan *plan, bool applied, uint64_t revision,
                               const char *error, const char *reason_id,
                               sw_format format) {
    if (format == SW_TEXT) {
        if (applied) printf("Applied: %s\nRevision: %" PRIu64 "\n", sw_action_name(plan->action), revision);
        else if (error) fprintf(stderr, "Not applied: %s\n", error);
        else printf("No change: %s\nRevision: %" PRIu64 "\n", sw_action_name(plan->action), revision);
        if (plan->child_id[0] && (applied || !error)) printf("Child: %s\n", plan->child_id);
        if (plan->dedicated_operation != SW_DEDICATED_NONE && (applied || !error))
            printf("Operation: %s\n", sw_dedicated_operation_name(plan->dedicated_operation));
        return;
    }
    printf("{\"schema\":\"%s\",\"action\":", SYNAPSE_WORKSPACES_SCHEMA_APPLY);
    synapse_json_string(stdout, sw_action_name(plan->action));
    printf(",\"applied\":%s,\"revision\":%" PRIu64, applied ? "true" : "false", revision);
    if (plan->child_id[0]) { fputs(",\"childId\":", stdout); synapse_json_string(stdout, plan->child_id); }
    if (plan->dedicated_operation != SW_DEDICATED_NONE) {
        fputs(",\"operation\":", stdout);
        synapse_json_string(stdout, sw_dedicated_operation_name(plan->dedicated_operation));
        fputs(",\"windowRef\":", stdout); synapse_json_string(stdout, plan->window_ref);
    }
    if (reason_id && *reason_id) {
        fputs(",\"reasonId\":", stdout);
        synapse_json_string(stdout, reason_id);
    }
    if (error && *error) { fputs(",\"error\":", stdout); synapse_json_string(stdout, error); }
    fputs("}\n", stdout);
}

static void print_apply(const sw_plan *plan, bool applied, uint64_t revision,
                        const char *error, sw_format format) {
    print_apply_detail(plan, applied, revision, error, NULL, format);
}

static int parse_uint64(const char *text, uint64_t *value) {
    if (!text || !*text || text[0] == '-') return -1;
    char *end = NULL;
    errno = 0;
    unsigned long long parsed = strtoull(text, &end, 10);
    if (errno || !end || *end) return -1;
    *value = (uint64_t)parsed;
    return 0;
}

typedef struct {
    sw_format format;
    int base;
    sw_lifetime lifetime;
    bool lifetime_set;
    const char *id;
    const char *window_ref;
    const char *confirm;
    uint64_t revision;
    bool revision_set;
    bool once;
} options;

static int parse_options(int argc, char **argv, int start, options *parsed) {
    memset(parsed, 0, sizeof(*parsed));
    parsed->format = SW_TEXT;
    parsed->lifetime = SW_EPHEMERAL;
    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            const char *value = argv[++i];
            if (strcmp(value, "json") == 0) parsed->format = SW_JSON;
            else if (strcmp(value, "text") == 0) parsed->format = SW_TEXT;
            else return -1;
        } else if (strcmp(argv[i], "--base") == 0 && i + 1 < argc) {
            char *end = NULL;
            long value = strtol(argv[++i], &end, 10);
            if (!end || *end || value < 1 || value > SYNAPSE_WORKSPACES_BASE_COUNT) return -1;
            parsed->base = (int)value;
        } else if (strcmp(argv[i], "--lifetime") == 0 && i + 1 < argc) {
            const char *value = argv[++i];
            if (strcmp(value, "ephemeral") == 0) parsed->lifetime = SW_EPHEMERAL;
            else if (strcmp(value, "persistent") == 0) parsed->lifetime = SW_PERSISTENT;
            else return -1;
            parsed->lifetime_set = true;
        } else if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) {
            parsed->id = argv[++i];
            if (!*parsed->id || strlen(parsed->id) > SW_ID_MAX) return -1;
        } else if (strcmp(argv[i], "--window-ref") == 0 && i + 1 < argc) {
            parsed->window_ref = argv[++i];
            if (strlen(parsed->window_ref) != 18
                || strncmp(parsed->window_ref, "w-", 2) != 0) return -1;
            for (size_t index = 2; index < 18; index++)
                if (!((parsed->window_ref[index] >= '0' && parsed->window_ref[index] <= '9')
                      || (parsed->window_ref[index] >= 'a'
                          && parsed->window_ref[index] <= 'f'))) return -1;
        } else if (strcmp(argv[i], "--confirm") == 0 && i + 1 < argc) {
            parsed->confirm = argv[++i];
            if (strlen(parsed->confirm) > SW_TOKEN_MAX) return -1;
        } else if (strcmp(argv[i], "--revision") == 0 && i + 1 < argc) {
            if (parse_uint64(argv[++i], &parsed->revision) != 0) return -1;
            parsed->revision_set = true;
        } else if (strcmp(argv[i], "--once") == 0 && !parsed->once) {
            parsed->once = true;
        } else return -1;
    }
    return 0;
}

static int topology_remove_child(sw_topology *topology, const char *id) {
    size_t index = topology ? topology->child_count : 0;
    if (!topology || !id) return -1;
    for (size_t i = 0; i < topology->child_count; i++)
        if (strcmp(topology->children[i].id, id) == 0) { index = i; break; }
    if (index == topology->child_count) return -1;
    for (size_t i = index + 1; i < topology->child_count; i++)
        topology->children[i - 1] = topology->children[i];
    topology->child_count--;
    return 0;
}

static void backend_return_to_base(const sw_window_observation *window, int base) {
    char target[8];
    snprintf(target, sizeof(target), "%d", base);
    (void)sw_backend_set_fullscreen(window->address, false);
    (void)sw_backend_move_window(window->address, target);
    (void)sw_backend_dispatch_workspace(target);
    (void)sw_backend_focus_window(window->address);
}

static void backend_return_to_child(const sw_window_observation *window,
                                    const char *workspace) {
    char target[SW_NAME_MAX + 6];
    snprintf(target, sizeof(target), "name:%s", workspace);
    (void)sw_backend_move_window(window->address, target);
    (void)sw_backend_dispatch_workspace(target);
    (void)sw_backend_focus_window(window->address);
    (void)sw_backend_set_fullscreen(window->address, true);
}

static bool backend_window_matches(const char *window_ref, const char *workspace,
                                   int fullscreen) {
    sw_window_observation observed;
    return sw_backend_active_window(&observed) == 0 && observed.available
        && strcmp(observed.ref, window_ref) == 0
        && strcmp(observed.workspace, workspace) == 0
        && observed.fullscreen == fullscreen;
}

static int apply_dedicated(const options *arguments) {
    int lock_fd = -1;
    if (sw_lock_acquire(&lock_fd) != 0) {
        perror("synapse-workspaces: lock");
        return 1;
    }
    sw_topology topology;
    if (sw_topology_load(&topology) != 0) {
        perror("synapse-workspaces: state");
        sw_lock_release(lock_fd);
        return 1;
    }
    sw_backend_snapshot snapshot;
    sw_window_observation window;
    (void)sw_backend_snapshot_load(&snapshot);
    (void)sw_backend_active_window(&window);
    sw_plan plan;
    sw_plan_build_dedicated(&topology, &snapshot, &window, &plan);
    if (!arguments->revision_set || !arguments->confirm || !arguments->window_ref) {
        fputs("synapse-workspaces: --window-ref, --revision and exact --confirm are required\n",
              stderr);
        sw_lock_release(lock_fd);
        return 2;
    }
    if (arguments->revision != topology.revision) {
        fputs("synapse-workspaces: topology revision changed\n", stderr);
        sw_lock_release(lock_fd);
        return 4;
    }
    if (!window.available || strcmp(arguments->window_ref, window.ref) != 0
        || strcmp(arguments->window_ref, plan.window_ref) != 0) {
        fputs("synapse-workspaces: active window changed\n", stderr);
        sw_lock_release(lock_fd);
        return 4;
    }
    if (!plan.ready || strcmp(arguments->confirm, plan.confirmation) != 0) {
        fputs(plan.ready ? "synapse-workspaces: confirmation does not match plan\n"
                         : "synapse-workspaces: plan is not ready\n", stderr);
        sw_lock_release(lock_fd);
        return 2;
    }
    bool old_existed = state_file_exists();
    sw_topology old = topology;
    sw_topology desired = topology;
    bool reload = getenv("HYPRLAND_INSTANCE_SIGNATURE") != NULL;
    char reason[SW_REASON_MAX + 1] = "";
    if (plan.dedicated_operation == SW_DEDICATED_ENTER) {
        sw_child child;
        if (sw_make_child(&desired, plan.base, SW_EPHEMERAL, &child) != 0) {
            sw_lock_release(lock_fd);
            return 1;
        }
        child.purpose = SW_CHILD_DEDICATED_FULLSCREEN;
        snprintf(child.window_ref, sizeof(child.window_ref), "%s", plan.window_ref);
        desired.children[desired.child_count++] = child;
        desired.next_ordinal++;
        desired.revision++;
        const char *record_error = NULL;
        const char *record_reason_id = NULL;
        if (sw_topology_save(&desired) != 0) {
            record_error = "could not write dedicated child state";
            record_reason_id = "synapse.workspaces.error.state-write";
        } else if (sw_config_apply(&desired, reload, reason, sizeof(reason)) != 0) {
            record_error = "could not project dedicated child configuration";
            record_reason_id = "synapse.workspaces.error.config-apply";
        }
        if (record_error) {
            (void)restore_topology(&old, old_existed);
            (void)sw_config_apply(&old, reload, reason, sizeof(reason));
            print_apply_detail(&plan, false, old.revision, record_error,
                               record_reason_id, arguments->format);
            sw_lock_release(lock_fd);
            return 1;
        }
        char target[SW_NAME_MAX + 6];
        snprintf(target, sizeof(target), "name:%s", plan.workspace);
        const char *transition_error = NULL;
        const char *transition_reason_id = NULL;
        if (sw_backend_move_window(window.address, target) != 0) {
            transition_error = "could not move window to dedicated child";
            transition_reason_id = "synapse.workspaces.error.move-window";
        } else if (sw_backend_dispatch_workspace(target) != 0) {
            transition_error = "could not activate dedicated child";
            transition_reason_id = "synapse.workspaces.error.activate-workspace";
        } else if (sw_backend_focus_window(window.address) != 0) {
            transition_error = "could not focus dedicated window";
            transition_reason_id = "synapse.workspaces.error.focus-window";
        } else if (sw_backend_set_fullscreen(window.address, true) != 0) {
            transition_error = "could not set dedicated fullscreen";
            transition_reason_id = "synapse.workspaces.error.set-fullscreen";
        } else if (!backend_window_matches(plan.window_ref, plan.workspace, 2)) {
            transition_error = "dedicated fullscreen verification failed";
            transition_reason_id = "synapse.workspaces.error.verify-fullscreen";
        }
        if (transition_error) {
            backend_return_to_base(&window, plan.base);
            (void)restore_topology(&old, old_existed);
            (void)sw_config_apply(&old, reload, reason, sizeof(reason));
            print_apply_detail(&plan, false, old.revision, transition_error,
                               transition_reason_id, arguments->format);
            sw_lock_release(lock_fd);
            return 1;
        }
        print_apply(&plan, true, desired.revision, NULL, arguments->format);
        sw_lock_release(lock_fd);
        return 0;
    }
    if (plan.dedicated_operation != SW_DEDICATED_EXIT
        || topology_remove_child(&desired, plan.child_id) != 0) {
        sw_lock_release(lock_fd);
        return 4;
    }
    char base_target[8];
    snprintf(base_target, sizeof(base_target), "%d", plan.base);
    const char *restore_error = NULL;
    const char *restore_reason_id = NULL;
    if (sw_backend_set_fullscreen(window.address, false) != 0) {
        restore_error = "could not unset dedicated fullscreen";
        restore_reason_id = "synapse.workspaces.error.unset-fullscreen";
    } else if (sw_backend_move_window(window.address, base_target) != 0) {
        restore_error = "could not restore window to base";
        restore_reason_id = "synapse.workspaces.error.move-window";
    } else if (sw_backend_dispatch_workspace(base_target) != 0) {
        restore_error = "could not activate base workspace";
        restore_reason_id = "synapse.workspaces.error.activate-workspace";
    } else if (sw_backend_focus_window(window.address) != 0) {
        restore_error = "could not focus restored window";
        restore_reason_id = "synapse.workspaces.error.focus-window";
    } else if (!backend_window_matches(plan.window_ref, base_target, 0)) {
        restore_error = "dedicated restoration verification failed";
        restore_reason_id = "synapse.workspaces.error.verify-restoration";
    }
    if (restore_error) {
        backend_return_to_child(&window, plan.workspace);
        print_apply_detail(&plan, false, old.revision, restore_error,
                           restore_reason_id, arguments->format);
        sw_lock_release(lock_fd);
        return 1;
    }
    desired.revision++;
    const char *remove_error = NULL;
    const char *remove_reason_id = NULL;
    if (sw_topology_save(&desired) != 0) {
        remove_error = "could not write dedicated child removal";
        remove_reason_id = "synapse.workspaces.error.state-write";
    } else if (sw_config_apply(&desired, reload, reason, sizeof(reason)) != 0) {
        remove_error = "could not project dedicated child removal";
        remove_reason_id = "synapse.workspaces.error.config-apply";
    }
    if (remove_error) {
        (void)restore_topology(&old, old_existed);
        (void)sw_config_apply(&old, reload, reason, sizeof(reason));
        backend_return_to_child(&window, plan.workspace);
        print_apply_detail(&plan, false, old.revision, remove_error,
                           remove_reason_id, arguments->format);
        sw_lock_release(lock_fd);
        return 1;
    }
    print_apply(&plan, true, desired.revision, NULL, arguments->format);
    sw_lock_release(lock_fd);
    return 0;
}

static int apply_plan(sw_plan_action action, const options *arguments) {
    int lock_fd = -1;
    if (sw_lock_acquire(&lock_fd) != 0) {
        perror("synapse-workspaces: lock");
        return 1;
    }
    sw_topology topology;
    if (sw_topology_load(&topology) != 0) {
        perror("synapse-workspaces: state");
        sw_lock_release(lock_fd);
        return 1;
    }
    sw_backend_snapshot snapshot;
    (void)sw_backend_snapshot_load(&snapshot);
    sw_plan plan;
    if (action == SW_PLAN_ENSURE_BASES) sw_plan_build_ensure(&topology, &plan);
    else if (action == SW_PLAN_CREATE_CHILD)
        sw_plan_build_create(&topology, arguments->base, arguments->lifetime, &plan);
    else sw_plan_build_remove(&topology, &snapshot, arguments->id, &plan);
    if (!arguments->revision_set || !arguments->confirm) {
        fputs("synapse-workspaces: --revision and exact --confirm are required\n", stderr);
        sw_lock_release(lock_fd);
        return 2;
    }
    if (arguments->revision != topology.revision) {
        fputs("synapse-workspaces: topology revision changed\n", stderr);
        sw_lock_release(lock_fd);
        return 4;
    }
    if (!plan.ready || strcmp(arguments->confirm, plan.confirmation) != 0) {
        fputs(plan.ready ? "synapse-workspaces: confirmation does not match plan\n"
                         : "synapse-workspaces: plan is not ready\n", stderr);
        sw_lock_release(lock_fd);
        return 2;
    }
    if (!plan.changed) {
        print_apply(&plan, false, topology.revision, NULL, arguments->format);
        sw_lock_release(lock_fd);
        return 0;
    }
    bool old_existed = state_file_exists();
    sw_topology old = topology;
    sw_topology desired = topology;
    if (action == SW_PLAN_CREATE_CHILD) {
        if (!snapshot.available) {
            fputs("synapse-workspaces: Hyprland capability unavailable\n", stderr);
            sw_lock_release(lock_fd);
            return 3;
        }
        sw_child child;
        if (sw_make_child(&desired, arguments->base, arguments->lifetime, &child) != 0) {
            sw_lock_release(lock_fd);
            return 1;
        }
        desired.children[desired.child_count++] = child;
        desired.next_ordinal++;
    } else if (action == SW_PLAN_REMOVE_CHILD) {
        size_t index = desired.child_count;
        for (size_t i = 0; i < desired.child_count; i++)
            if (strcmp(desired.children[i].id, arguments->id) == 0) { index = i; break; }
        if (index == desired.child_count) {
            sw_lock_release(lock_fd);
            return 4;
        }
        for (size_t i = index + 1; i < desired.child_count; i++) desired.children[i - 1] = desired.children[i];
        desired.child_count--;
    }
    desired.revision++;
    if (sw_topology_save(&desired) != 0) {
        perror("synapse-workspaces: write state");
        sw_lock_release(lock_fd);
        return 1;
    }
    char reason[SW_REASON_MAX + 1] = "";
    bool reload = getenv("HYPRLAND_INSTANCE_SIGNATURE") != NULL;
    if (sw_config_apply(&desired, reload, reason, sizeof(reason)) != 0) {
        (void)restore_topology(&old, old_existed);
        print_apply(&plan, false, old.revision, reason, arguments->format);
        sw_lock_release(lock_fd);
        return 1;
    }
    if (action == SW_PLAN_CREATE_CHILD) {
        char target[SW_NAME_MAX + 6];
        snprintf(target, sizeof(target), "name:%s", plan.workspace);
        if (sw_backend_dispatch_workspace(target) != 0) {
            (void)restore_topology(&old, old_existed);
            (void)sw_config_apply(&old, reload, reason, sizeof(reason));
            print_apply(&plan, false, old.revision,
                        "workspace activation failed; topology restored", arguments->format);
            sw_lock_release(lock_fd);
            return 1;
        }
    }
    print_apply(&plan, true, desired.revision, NULL, arguments->format);
    sw_lock_release(lock_fd);
    return 0;
}

static int activate_target(const sw_topology *topology, const char *target, sw_format format) {
    char workspace[SW_NAME_MAX + 6];
    if (strncmp(target, "base:", 5) == 0 && strlen(target) == 6
        && target[5] >= '1' && target[5] <= '4') {
        snprintf(workspace, sizeof(workspace), "%c", target[5]);
    } else {
        const sw_child *child = sw_find_child(topology, target);
        if (!child) {
            fputs("synapse-workspaces: invalid target\n", stderr);
            return 2;
        }
        snprintf(workspace, sizeof(workspace), "name:%s", child->workspace);
    }
    if (sw_backend_dispatch_workspace(workspace) != 0) {
        fputs("synapse-workspaces: Hyprland capability unavailable\n", stderr);
        return 3;
    }
    if (format == SW_JSON) {
        printf("{\"schema\":\"%s\",\"action\":\"activate\",\"changed\":true,\"target\":",
               SYNAPSE_WORKSPACES_SCHEMA_ACTION);
        synapse_json_string(stdout, target);
        fputs("}\n", stdout);
    } else printf("Activated: %s\n", target);
    return 0;
}

static int navigate(const sw_topology *topology, const char *direction, sw_format format) {
    sw_backend_snapshot snapshot;
    if (sw_backend_snapshot_load(&snapshot) != 0 || !snapshot.available) {
        fputs("synapse-workspaces: Hyprland capability unavailable\n", stderr);
        return 3;
    }
    const sw_child *current = NULL;
    size_t current_index = 0;
    for (size_t i = 0; i < topology->child_count; i++)
        if (strcmp(topology->children[i].workspace, snapshot.current_name) == 0) {
            current = &topology->children[i]; current_index = i; break;
        }
    const sw_child *target_child = NULL;
    int target_base = 0;
    if (!current && snapshot.current_id >= 1
        && snapshot.current_id <= SYNAPSE_WORKSPACES_BASE_COUNT) {
        if (strcmp(direction, "down") == 0) {
            for (size_t i = 0; i < topology->child_count; i++)
                if (topology->children[i].base == snapshot.current_id) {
                    target_child = &topology->children[i]; break;
                }
        }
    } else if (current) {
        if (strcmp(direction, "up") == 0) {
            target_base = current->base;
            for (size_t i = current_index; i > 0; i--)
                if (topology->children[i - 1].base == current->base) {
                    target_child = &topology->children[i - 1]; target_base = 0; break;
                }
        } else {
            for (size_t i = current_index + 1; i < topology->child_count; i++)
                if (topology->children[i].base == current->base) {
                    target_child = &topology->children[i]; break;
                }
        }
    }
    if (!target_child && !target_base) {
        if (format == SW_JSON)
            printf("{\"schema\":\"%s\",\"action\":\"navigate\",\"direction\":\"%s\",\"changed\":false,\"reason\":\"boundary\"}\n",
                   SYNAPSE_WORKSPACES_SCHEMA_ACTION, direction);
        else puts("No vertical workspace in that direction.");
        return 0;
    }
    char workspace[SW_NAME_MAX + 6];
    char target[SW_ID_MAX + 8];
    if (target_child) {
        snprintf(workspace, sizeof(workspace), "name:%s", target_child->workspace);
        snprintf(target, sizeof(target), "%s", target_child->id);
    } else {
        snprintf(workspace, sizeof(workspace), "%d", target_base);
        snprintf(target, sizeof(target), "base:%d", target_base);
    }
    if (sw_backend_dispatch_workspace(workspace) != 0) {
        fputs("synapse-workspaces: workspace navigation failed\n", stderr);
        return 1;
    }
    int visual_base = target_child ? target_child->base : target_base;
    bool visual_feedback = sw_backend_transition(direction,
                                                  target_child ? "child" : "base",
                                                  visual_base,
                                                  target_child ? target_child->id : NULL) == 0;
    if (format == SW_JSON) {
        printf("{\"schema\":\"%s\",\"action\":\"navigate\",\"direction\":\"%s\",\"changed\":true,\"target\":",
               SYNAPSE_WORKSPACES_SCHEMA_ACTION, direction);
        synapse_json_string(stdout, target);
        printf(",\"visualFeedback\":%s}\n", visual_feedback ? "true" : "false");
    } else printf("Navigated %s to %s\n", direction, target);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(stderr); return 2; }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) { usage(stdout); return 0; }
    if (strcmp(argv[1], "--version") == 0) { puts("synapse-workspaces " SYNAPSE_WORKSPACES_VERSION); return 0; }
    if (strcmp(argv[1], "status") == 0) {
        options arguments;
        if (parse_options(argc, argv, 2, &arguments) != 0 || arguments.base
            || arguments.lifetime_set || arguments.id || arguments.window_ref
            || arguments.confirm || arguments.revision_set || arguments.once) {
            usage(stderr); return 2;
        }
        sw_topology topology;
        if (sw_topology_load(&topology) != 0) { perror("synapse-workspaces: state"); return 1; }
        sw_backend_snapshot snapshot;
        if (sw_backend_snapshot_load(&snapshot) != 0) memset(&snapshot, 0, sizeof(snapshot));
        print_status(&topology, &snapshot, arguments.format);
        return 0;
    }
    if (strcmp(argv[1], "plan") == 0 || strcmp(argv[1], "apply") == 0) {
        if (argc < 3) { usage(stderr); return 2; }
        sw_plan_action action;
        if (strcmp(argv[2], "ensure-bases") == 0) action = SW_PLAN_ENSURE_BASES;
        else if (strcmp(argv[2], "create-child") == 0) action = SW_PLAN_CREATE_CHILD;
        else if (strcmp(argv[2], "remove-child") == 0) action = SW_PLAN_REMOVE_CHILD;
        else if (strcmp(argv[2], "dedicated-fullscreen") == 0)
            action = SW_PLAN_DEDICATED_FULLSCREEN;
        else { usage(stderr); return 2; }
        options arguments;
        bool applying = strcmp(argv[1], "apply") == 0;
        if (parse_options(argc, argv, 3, &arguments) != 0 || arguments.once
            || (!applying && (arguments.confirm || arguments.revision_set))
            || (action == SW_PLAN_CREATE_CHILD
                && (!arguments.base || !arguments.lifetime_set || arguments.id
                    || arguments.window_ref))
            || (action == SW_PLAN_REMOVE_CHILD
                && (!arguments.id || arguments.base || arguments.lifetime_set
                    || arguments.window_ref))
            || (action == SW_PLAN_ENSURE_BASES
                && (arguments.base || arguments.lifetime_set || arguments.id
                    || arguments.window_ref))
            || (action == SW_PLAN_DEDICATED_FULLSCREEN
                && (arguments.base || arguments.lifetime_set || arguments.id
                    || (applying && !arguments.window_ref)
                    || (!applying && arguments.window_ref)))) {
            usage(stderr); return 2;
        }
        if (applying)
            return action == SW_PLAN_DEDICATED_FULLSCREEN
                ? apply_dedicated(&arguments) : apply_plan(action, &arguments);
        sw_topology topology;
        if (sw_topology_load(&topology) != 0) { perror("synapse-workspaces: state"); return 1; }
        sw_plan plan;
        if (action == SW_PLAN_ENSURE_BASES) sw_plan_build_ensure(&topology, &plan);
        else if (action == SW_PLAN_CREATE_CHILD)
            sw_plan_build_create(&topology, arguments.base, arguments.lifetime, &plan);
        else if (action == SW_PLAN_REMOVE_CHILD) {
            sw_backend_snapshot snapshot;
            (void)sw_backend_snapshot_load(&snapshot);
            sw_plan_build_remove(&topology, &snapshot, arguments.id, &plan);
        } else {
            sw_backend_snapshot snapshot;
            sw_window_observation window;
            (void)sw_backend_snapshot_load(&snapshot);
            (void)sw_backend_active_window(&window);
            sw_plan_build_dedicated(&topology, &snapshot, &window, &plan);
        }
        print_plan(&plan, arguments.format);
        return plan.ready ? 0 : 3;
    }
    if (strcmp(argv[1], "reconcile") == 0 || strcmp(argv[1], "watch") == 0) {
        options arguments;
        bool watching = strcmp(argv[1], "watch") == 0;
        if (parse_options(argc, argv, 2, &arguments) != 0 || arguments.base
            || arguments.lifetime_set || arguments.id || arguments.window_ref
            || arguments.confirm || arguments.revision_set
            || (!watching && arguments.once)) { usage(stderr); return 2; }
        return watching ? sw_watch_run(arguments.format, arguments.once)
                        : sw_dedicated_reconcile(arguments.format, true);
    }
    if (strcmp(argv[1], "activate") == 0) {
        if (argc < 3) { usage(stderr); return 2; }
        options arguments;
        if (parse_options(argc, argv, 3, &arguments) != 0 || arguments.base
            || arguments.lifetime_set || arguments.id || arguments.window_ref
            || arguments.confirm || arguments.revision_set || arguments.once) {
            usage(stderr); return 2;
        }
        sw_topology topology;
        if (sw_topology_load(&topology) != 0) { perror("synapse-workspaces: state"); return 1; }
        return activate_target(&topology, argv[2], arguments.format);
    }
    if (strcmp(argv[1], "overview") == 0) {
        if (argc < 3 || (strcmp(argv[2], "show") != 0
            && strcmp(argv[2], "hide") != 0
            && strcmp(argv[2], "dismiss") != 0)) {
            usage(stderr); return 2;
        }
        options arguments;
        if (parse_options(argc, argv, 3, &arguments) != 0 || arguments.base
            || arguments.lifetime_set || arguments.id || arguments.window_ref
            || arguments.confirm || arguments.revision_set || arguments.once) {
            usage(stderr); return 2;
        }
        if (strcmp(argv[2], "dismiss") == 0) {
            int dismissed = sw_backend_overview_dismiss();
            if (dismissed < 0) {
                fputs("synapse-workspaces: overview provider unavailable\n", stderr);
                return 3;
            }
            if (arguments.format == SW_JSON)
                printf("{\"schema\":\"%s\",\"action\":\"overview\",\"state\":\"hidden\",\"changed\":%s}\n",
                       SYNAPSE_WORKSPACES_SCHEMA_ACTION, dismissed ? "true" : "false");
            else printf("Overview: %s\n", dismissed ? "hidden" : "not open");
            return dismissed ? 0 : 1;
        }
        bool show = strcmp(argv[2], "show") == 0;
        if (sw_backend_overview(show) != 0) {
            fputs("synapse-workspaces: overview provider unavailable\n", stderr);
            return 3;
        }
        if (arguments.format == SW_JSON)
            printf("{\"schema\":\"%s\",\"action\":\"overview\",\"state\":\"%s\",\"changed\":true}\n",
                   SYNAPSE_WORKSPACES_SCHEMA_ACTION, show ? "visible" : "hidden");
        else printf("Overview: %s\n", show ? "visible" : "hidden");
        return 0;
    }
    if (strcmp(argv[1], "navigate") == 0) {
        if (argc < 3 || (strcmp(argv[2], "up") != 0 && strcmp(argv[2], "down") != 0)) {
            usage(stderr); return 2;
        }
        options arguments;
        if (parse_options(argc, argv, 3, &arguments) != 0 || arguments.base
            || arguments.lifetime_set || arguments.id || arguments.window_ref
            || arguments.confirm || arguments.revision_set || arguments.once) {
            usage(stderr); return 2;
        }
        sw_topology topology;
        if (sw_topology_load(&topology) != 0) { perror("synapse-workspaces: state"); return 1; }
        return navigate(&topology, argv[2], arguments.format);
    }
    usage(stderr);
    return 2;
}
