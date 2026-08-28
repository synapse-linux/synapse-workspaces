// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L

#include "workspaces_internal.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static int absolute_override(const char *name, char *buffer, size_t size) {
    const char *value = getenv(name);
    if (!value || !*value) return 1;
    if (value[0] != '/' || strlen(value) >= size) {
        errno = EINVAL;
        return -1;
    }
    memcpy(buffer, value, strlen(value) + 1);
    return 0;
}

int sw_state_path(char *buffer, size_t size) {
    int overridden = absolute_override("SYNAPSE_WORKSPACES_STATE", buffer, size);
    if (overridden <= 0) return overridden;
    char home[SYNAPSE_PATH_MAX];
    const char *state = synapse_xdg_state_home(home, sizeof(home));
    if (!state) return -1;
    int written = snprintf(buffer, size, "%s/synapse/workspaces/topology.json", state);
    if (written < 0 || (size_t)written >= size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

int sw_config_path(char *buffer, size_t size) {
    int overridden = absolute_override("SYNAPSE_WORKSPACES_CONFIG", buffer, size);
    if (overridden <= 0) return overridden;
    char home[SYNAPSE_PATH_MAX];
    const char *config = synapse_xdg_config_home(home, sizeof(home));
    if (!config) return -1;
    int written = snprintf(buffer, size, "%s/hypr/conf.d/45-synapse-workspaces.conf", config);
    if (written < 0 || (size_t)written >= size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static int ensure_regular_or_missing(const char *path) {
    if (!path || path[0] != '/' || strlen(path) >= SYNAPSE_PATH_MAX) {
        errno = EINVAL;
        return -1;
    }
    char parent[SYNAPSE_PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", path);
    for (char *cursor = parent + 1; *cursor; cursor++) {
        if (*cursor != '/') continue;
        *cursor = '\0';
        struct stat directory;
        if (lstat(parent, &directory) == 0) {
            if (!S_ISDIR(directory.st_mode)) {
                errno = EINVAL;
                return -1;
            }
        } else if (errno == ENOENT) {
            *cursor = '/';
            break;
        } else return -1;
        *cursor = '/';
    }
    struct stat info;
    if (lstat(path, &info) != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(info.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int sw_lock_acquire(int *fd_out) {
    char state_path[SYNAPSE_PATH_MAX];
    char lock_path[SYNAPSE_PATH_MAX];
    if (!fd_out || sw_state_path(state_path, sizeof(state_path)) != 0
        || ensure_regular_or_missing(state_path) != 0) return -1;
    int written = snprintf(lock_path, sizeof(lock_path), "%s.lock", state_path);
    if (written < 0 || (size_t)written >= sizeof(lock_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    char directory[SYNAPSE_PATH_MAX];
    const char *slash = strrchr(lock_path, '/');
    if (!slash || slash == lock_path) {
        errno = EINVAL;
        return -1;
    }
    size_t length = (size_t)(slash - lock_path);
    if (length >= sizeof(directory)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(directory, lock_path, length);
    directory[length] = '\0';
    if (synapse_mkdir_p(directory, 0700) != 0) return -1;
    int fd = open(lock_path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    struct stat info;
    if (fstat(fd, &info) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    if (!S_ISREG(info.st_mode)) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    if (fchmod(fd, 0600) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    if (flock(fd, LOCK_EX) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    *fd_out = fd;
    return 0;
}

void sw_lock_release(int fd) {
    if (fd >= 0) {
        (void)flock(fd, LOCK_UN);
        close(fd);
    }
}

static bool valid_child_id(const char *id, int base, unsigned ordinal) {
    char expected[SW_ID_MAX + 1];
    int written = snprintf(expected, sizeof(expected), "b%d-c%u", base, ordinal);
    return written > 0 && (size_t)written < sizeof(expected) && strcmp(expected, id) == 0;
}

static bool valid_workspace(const char *workspace, int base, unsigned ordinal) {
    char expected[SW_NAME_MAX + 1];
    int written = snprintf(expected, sizeof(expected), "synapse-child-b%d-c%u", base, ordinal);
    return written > 0 && (size_t)written < sizeof(expected) && strcmp(expected, workspace) == 0;
}

static bool valid_window_ref(const char *value) {
    if (!value || strlen(value) != 18 || value[0] != 'w' || value[1] != '-') return false;
    for (size_t i = 2; i < 18; i++)
        if (!isxdigit((unsigned char)value[i]) || isupper((unsigned char)value[i])) return false;
    return true;
}

int sw_topology_load(sw_topology *topology) {
    if (!topology) {
        errno = EINVAL;
        return -1;
    }
    memset(topology, 0, sizeof(*topology));
    topology->next_ordinal = 1;
    char path[SYNAPSE_PATH_MAX];
    if (sw_state_path(path, sizeof(path)) != 0 || ensure_regular_or_missing(path) != 0) return -1;
    size_t size = 0;
    char *data = synapse_read_file(path, 64U * 1024U, &size);
    if (!data) return errno == ENOENT ? 0 : -1;
    if (size == 64U * 1024U) {
        free(data);
        errno = EFBIG;
        return -1;
    }
    json_tokener *tokener = json_tokener_new();
    if (!tokener) {
        free(data);
        errno = ENOMEM;
        return -1;
    }
    json_object *root = json_tokener_parse_ex(tokener, data, (int)size);
    enum json_tokener_error error = json_tokener_get_error(tokener);
    size_t parsed = json_tokener_get_parse_end(tokener);
    bool trailing = false;
    for (size_t index = parsed; index < size; index++)
        if (!isspace((unsigned char)data[index])) { trailing = true; break; }
    free(data);
    json_tokener_free(tokener);
    if (!root || error != json_tokener_success || trailing
        || !json_object_is_type(root, json_type_object)) {
        if (root) json_object_put(root);
        errno = EINVAL;
        return -1;
    }
    json_object *schema = NULL, *revision = NULL, *next = NULL, *children = NULL;
    bool ok = json_object_object_get_ex(root, "schema", &schema)
        && json_object_is_type(schema, json_type_string)
        && (strcmp(json_object_get_string(schema), SYNAPSE_WORKSPACES_SCHEMA_STATE) == 0
            || strcmp(json_object_get_string(schema), SYNAPSE_WORKSPACES_SCHEMA_STATE_V2) == 0
            || strcmp(json_object_get_string(schema), SYNAPSE_WORKSPACES_SCHEMA_STATE_V1) == 0)
        && json_object_object_get_ex(root, "revision", &revision)
        && json_object_is_type(revision, json_type_int)
        && json_object_get_int64(revision) >= 0
        && json_object_object_get_ex(root, "nextOrdinal", &next)
        && json_object_is_type(next, json_type_int)
        && json_object_get_int64(next) >= 1
        && json_object_get_int64(next) <= 1000000
        && json_object_object_get_ex(root, "children", &children)
        && json_object_is_type(children, json_type_array)
        && json_object_array_length(children) <= SYNAPSE_WORKSPACES_MAX_CHILDREN;
    if (!ok) goto invalid;
    const char *schema_value = json_object_get_string(schema);
    bool state_v3 = strcmp(schema_value, SYNAPSE_WORKSPACES_SCHEMA_STATE) == 0;
    bool state_v2 = strcmp(schema_value, SYNAPSE_WORKSPACES_SCHEMA_STATE_V2) == 0;
    bool state_has_metadata = state_v2 || state_v3;
    topology->revision = (uint64_t)json_object_get_int64(revision);
    topology->next_ordinal = (unsigned)json_object_get_int64(next);
    topology->child_count = json_object_array_length(children);
    unsigned maximum_ordinal = 0;
    size_t dedicated_count = 0;
    size_t per_base[SYNAPSE_WORKSPACES_BASE_COUNT + 1] = {0};
    for (size_t i = 0; i < topology->child_count; i++) {
        json_object *entry = json_object_array_get_idx(children, i);
        json_object *id = NULL, *workspace = NULL, *base = NULL, *ordinal = NULL,
                    *lifetime = NULL, *purpose = NULL, *window_ref = NULL;
        if (!entry || !json_object_is_type(entry, json_type_object)
            || !json_object_object_get_ex(entry, "id", &id)
            || !json_object_is_type(id, json_type_string)
            || !json_object_object_get_ex(entry, "workspace", &workspace)
            || !json_object_is_type(workspace, json_type_string)
            || !json_object_object_get_ex(entry, "base", &base)
            || !json_object_is_type(base, json_type_int)
            || !json_object_object_get_ex(entry, "ordinal", &ordinal)
            || !json_object_is_type(ordinal, json_type_int)
            || !json_object_object_get_ex(entry, "lifetime", &lifetime)
            || !json_object_is_type(lifetime, json_type_string)) goto invalid;
        int base_value = json_object_get_int(base);
        int64_t ordinal_value = json_object_get_int64(ordinal);
        const char *id_value = json_object_get_string(id);
        const char *workspace_value = json_object_get_string(workspace);
        const char *lifetime_value = json_object_get_string(lifetime);
        sw_child_purpose purpose_value = SW_CHILD_GENERAL;
        const char *window_ref_value = NULL;
        bool has_purpose = json_object_object_get_ex(entry, "purpose", &purpose);
        bool has_window_ref = json_object_object_get_ex(entry, "windowRef", &window_ref);
        if (has_purpose) {
            if (!state_has_metadata || !json_object_is_type(purpose, json_type_string))
                goto invalid;
            const char *text = json_object_get_string(purpose);
            if (strcmp(text, "general") == 0) purpose_value = SW_CHILD_GENERAL;
            else if (strcmp(text, "dedicated-fullscreen") == 0)
                purpose_value = SW_CHILD_DEDICATED_FULLSCREEN;
            else goto invalid;
        }
        if (has_window_ref) {
            if (!state_has_metadata || !json_object_is_type(window_ref, json_type_string))
                goto invalid;
            window_ref_value = json_object_get_string(window_ref);
        }
        if ((purpose_value == SW_CHILD_DEDICATED_FULLSCREEN
             && (strcmp(lifetime_value, "ephemeral") != 0
                 || !has_window_ref || !valid_window_ref(window_ref_value)))
            || (purpose_value == SW_CHILD_GENERAL && has_window_ref)) goto invalid;
        if (base_value < 1 || base_value > SYNAPSE_WORKSPACES_BASE_COUNT
            || ordinal_value < 1 || ordinal_value > 1000000
            || !valid_child_id(id_value, base_value, (unsigned)ordinal_value)
            || !valid_workspace(workspace_value, base_value, (unsigned)ordinal_value)
            || (strcmp(lifetime_value, "ephemeral") != 0
                && strcmp(lifetime_value, "persistent") != 0)) goto invalid;
        sw_child *child = &topology->children[i];
        snprintf(child->id, sizeof(child->id), "%s", id_value);
        snprintf(child->workspace, sizeof(child->workspace), "%s", workspace_value);
        child->base = base_value;
        child->ordinal = (unsigned)ordinal_value;
        child->lifetime = strcmp(lifetime_value, "persistent") == 0 ? SW_PERSISTENT : SW_EPHEMERAL;
        child->purpose = purpose_value;
        if (purpose_value == SW_CHILD_DEDICATED_FULLSCREEN) {
            dedicated_count++;
            if (dedicated_count > 1 && !state_v3) goto invalid;
        }
        if (window_ref_value)
            snprintf(child->window_ref, sizeof(child->window_ref), "%s", window_ref_value);
        if (++per_base[base_value] > SYNAPSE_WORKSPACES_MAX_CHILDREN_PER_BASE) goto invalid;
        if (child->ordinal > maximum_ordinal) maximum_ordinal = child->ordinal;
        for (size_t previous = 0; previous < i; previous++) {
            if (strcmp(topology->children[previous].id, child->id) == 0) goto invalid;
            if (child->purpose == SW_CHILD_DEDICATED_FULLSCREEN
                && topology->children[previous].purpose == SW_CHILD_DEDICATED_FULLSCREEN
                && strcmp(topology->children[previous].window_ref,
                          child->window_ref) == 0) goto invalid;
        }
    }
    if (topology->next_ordinal <= maximum_ordinal
        || (state_v2 && dedicated_count != 1)
        || (state_v3 && dedicated_count < 2)) goto invalid;
    json_object_put(root);
    return 0;

invalid:
    json_object_put(root);
    errno = EINVAL;
    return -1;
}

int sw_topology_render(const sw_topology *topology, char **data_out, size_t *size_out) {
    if (!topology || !data_out || !size_out) {
        errno = EINVAL;
        return -1;
    }
    json_object *root = json_object_new_object();
    json_object *children = json_object_new_array();
    if (!root || !children) {
        if (root) json_object_put(root);
        if (children) json_object_put(children);
        errno = ENOMEM;
        return -1;
    }
    size_t dedicated_count = 0;
    for (size_t i = 0; i < topology->child_count; i++)
        if (topology->children[i].purpose == SW_CHILD_DEDICATED_FULLSCREEN)
            dedicated_count++;
    const char *schema = dedicated_count > 1 ? SYNAPSE_WORKSPACES_SCHEMA_STATE
        : dedicated_count == 1 ? SYNAPSE_WORKSPACES_SCHEMA_STATE_V2
                               : SYNAPSE_WORKSPACES_SCHEMA_STATE_V1;
    bool state_has_metadata = dedicated_count > 0;
    json_object_object_add(root, "schema", json_object_new_string(schema));
    json_object_object_add(root, "revision", json_object_new_int64((int64_t)topology->revision));
    json_object_object_add(root, "nextOrdinal", json_object_new_int64(topology->next_ordinal));
    for (size_t i = 0; i < topology->child_count; i++) {
        const sw_child *child = &topology->children[i];
        json_object *entry = json_object_new_object();
        if (!entry) {
            json_object_put(root);
            json_object_put(children);
            errno = ENOMEM;
            return -1;
        }
        json_object_object_add(entry, "id", json_object_new_string(child->id));
        json_object_object_add(entry, "workspace", json_object_new_string(child->workspace));
        json_object_object_add(entry, "base", json_object_new_int(child->base));
        json_object_object_add(entry, "ordinal", json_object_new_int64(child->ordinal));
        json_object_object_add(entry, "lifetime", json_object_new_string(sw_lifetime_name(child->lifetime)));
        if (state_has_metadata)
            json_object_object_add(entry, "purpose", json_object_new_string(sw_child_purpose_name(child->purpose)));
        if (child->purpose == SW_CHILD_DEDICATED_FULLSCREEN)
            json_object_object_add(entry, "windowRef", json_object_new_string(child->window_ref));
        json_object_array_add(children, entry);
    }
    json_object_object_add(root, "children", children);
    const char *serialized = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN);
    size_t length = strlen(serialized);
    char *copy = malloc(length + 2);
    if (!copy) {
        json_object_put(root);
        errno = ENOMEM;
        return -1;
    }
    memcpy(copy, serialized, length);
    copy[length++] = '\n';
    copy[length] = '\0';
    json_object_put(root);
    *data_out = copy;
    *size_out = length;
    return 0;
}

int sw_topology_save(const sw_topology *topology) {
    char path[SYNAPSE_PATH_MAX];
    char *data = NULL;
    size_t size = 0;
    if (sw_state_path(path, sizeof(path)) != 0 || ensure_regular_or_missing(path) != 0
        || sw_topology_render(topology, &data, &size) != 0) return -1;
    int result = synapse_atomic_write(path, data, size, 0600);
    free(data);
    return result;
}

int sw_config_render(const sw_topology *topology, char **data_out, size_t *size_out) {
    if (!topology || !data_out || !size_out) {
        errno = EINVAL;
        return -1;
    }
    size_t capacity = 8192;
    char *data = calloc(1, capacity);
    if (!data) return -1;
    size_t used = 0;
#define APPEND(...) do { \
    int count = snprintf(data + used, capacity - used, __VA_ARGS__); \
    if (count < 0 || (size_t)count >= capacity - used) { free(data); errno = EOVERFLOW; return -1; } \
    used += (size_t)count; \
} while (0)
    APPEND("# Managed by synapse-workspaces. Declarative data only.\n"
           "exec-once = /usr/bin/synapse-workspaces watch --format json\n\n"
           "gestures {\n"
           "    workspace_swipe_create_new = false\n"
           "}\n\n");
    for (int base = 1; base <= SYNAPSE_WORKSPACES_BASE_COUNT; base++)
        APPEND("workspace = %d, persistent:true\n", base);
    for (size_t i = 0; i < topology->child_count; i++)
        if (topology->children[i].lifetime == SW_PERSISTENT)
            APPEND("workspace = name:%s, persistent:true\n", topology->children[i].workspace);
#undef APPEND
    *data_out = data;
    *size_out = used;
    return 0;
}

int sw_config_matches(const sw_topology *topology, bool *matches_out) {
    char path[SYNAPSE_PATH_MAX];
    char *expected = NULL;
    size_t expected_size = 0;
    if (!matches_out || sw_config_path(path, sizeof(path)) != 0
        || sw_config_render(topology, &expected, &expected_size) != 0) return -1;
    if (ensure_regular_or_missing(path) != 0) {
        free(expected);
        return -1;
    }
    size_t actual_size = 0;
    char *actual = synapse_read_file(path, 64U * 1024U, &actual_size);
    if (!actual && errno != ENOENT) {
        free(expected);
        return -1;
    }
    *matches_out = actual && actual_size == expected_size
        && memcmp(actual, expected, expected_size) == 0;
    free(actual);
    free(expected);
    return 0;
}

int sw_config_apply(const sw_topology *topology, bool reload, char *reason, size_t reason_size) {
    char path[SYNAPSE_PATH_MAX];
    char temporary[] = "/tmp/synapse-workspaces-hypr.XXXXXX";
    char *data = NULL;
    char *old = NULL;
    size_t size = 0, old_size = 0;
    bool old_existed = false;
    if (sw_config_path(path, sizeof(path)) != 0 || ensure_regular_or_missing(path) != 0
        || sw_config_render(topology, &data, &size) != 0) goto fail;
    old = synapse_read_file(path, 64U * 1024U, &old_size);
    old_existed = old != NULL;
    if (!old && errno != ENOENT) goto fail;
    int fd = mkstemp(temporary);
    if (fd < 0) goto fail;
    size_t offset = 0;
    while (offset < size) {
        ssize_t count = write(fd, data + offset, size - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            close(fd);
            unlink(temporary);
            goto fail;
        }
        offset += (size_t)count;
    }
    if (fsync(fd) != 0 || close(fd) != 0) {
        unlink(temporary);
        goto fail;
    }
    if (sw_backend_verify(temporary) != 0) {
        unlink(temporary);
        errno = EINVAL;
        if (reason) snprintf(reason, reason_size, "Hyprland rejected generated configuration");
        goto fail;
    }
    unlink(temporary);
    if (synapse_atomic_write(path, data, size, 0600) != 0) goto fail;
    if (reload && sw_backend_reload() != 0) {
        if (old_existed) (void)synapse_atomic_write(path, old, old_size, 0600);
        else (void)unlink(path);
        (void)sw_backend_reload();
        if (reason) snprintf(reason, reason_size, "Hyprland reload failed; configuration restored");
        errno = EIO;
        goto fail;
    }
    free(data);
    free(old);
    return 0;

fail:
    if (reason && !*reason) snprintf(reason, reason_size, "%s", strerror(errno));
    free(data);
    free(old);
    return -1;
}

const sw_child *sw_find_child(const sw_topology *topology, const char *id) {
    if (!topology || !id) return NULL;
    for (size_t i = 0; i < topology->child_count; i++)
        if (strcmp(topology->children[i].id, id) == 0) return &topology->children[i];
    return NULL;
}

sw_child *sw_find_child_mut(sw_topology *topology, const char *id) {
    return (sw_child *)sw_find_child(topology, id);
}

size_t sw_children_for_base(const sw_topology *topology, int base) {
    size_t count = 0;
    if (!topology) return 0;
    for (size_t i = 0; i < topology->child_count; i++)
        if (topology->children[i].base == base) count++;
    return count;
}

int sw_make_child(const sw_topology *topology, int base, sw_lifetime lifetime, sw_child *child) {
    if (!topology || !child || base < 1 || base > SYNAPSE_WORKSPACES_BASE_COUNT
        || topology->child_count >= SYNAPSE_WORKSPACES_MAX_CHILDREN
        || sw_children_for_base(topology, base) >= SYNAPSE_WORKSPACES_MAX_CHILDREN_PER_BASE
        || topology->next_ordinal < 1 || topology->next_ordinal > 1000000) {
        errno = EINVAL;
        return -1;
    }
    memset(child, 0, sizeof(*child));
    child->base = base;
    child->ordinal = topology->next_ordinal;
    child->lifetime = lifetime;
    int id_count = snprintf(child->id, sizeof(child->id), "b%d-c%u", base, child->ordinal);
    int name_count = snprintf(child->workspace, sizeof(child->workspace),
                              "synapse-child-b%d-c%u", base, child->ordinal);
    if (id_count < 0 || (size_t)id_count >= sizeof(child->id)
        || name_count < 0 || (size_t)name_count >= sizeof(child->workspace)) {
        errno = EOVERFLOW;
        return -1;
    }
    return 0;
}
