// SPDX-License-Identifier: MIT
workspace "synapse-workspaces" "C17 Workspace Topology Authority for Synapse Linux desktops (0.1.0-alpha.7)" {

    model {
        desktopUser = person "Synapse Desktop User" "Operates four horizontal base desktops, vertical child desktops, 3-finger gestures, Super+F dedicated fullscreen, and CLI."

        gestureBroker = softwareSystem "Gesture & Keybinding Brokers" "Dispatches 3-finger vertical/horizontal bindings, Super+F dedicated fullscreen, and overview dismiss via direct argv." "External"
        quickshell = softwareSystem "Quickshell Presentation Host" "Renders workspace overview, bar projections, and vertical transition feedback via qs -c synapse IPC." "External"
        synapseSurface = softwareSystem "synapse-surface" "Peer surface broker owning 4-finger vertical gestures; calls overview dismiss before opening drawers." "External"
        hyprland = softwareSystem "Hyprland Compositor" "Wayland compositor providing hyprctl JSON queries, native-Lua/legacy dispatchers, config verification, and .socket2.sock events." "External"
        xdgStorage = softwareSystem "XDG Local Storage" "User-owned mode 0600 topology.json, topology.json.lock, 45-synapse-workspaces.conf, and watch.lock." "External"

        synapseWorkspaces = softwareSystem "synapse-workspaces" "Authoritative C17 workspace topology engine, plan/apply transaction coordinator, reconciler, and event watcher." {
            cliCore = container "synapse-workspaces CLI & Watcher Binary" "Single hardened C17 PIE executable (/usr/bin/synapse-workspaces) linking libsynapse-core and libjson-c." "C17 / POSIX" {
                cliCoordinator = component "CLI & Plan/Apply Coordinator" "Parses CLI commands, builds non-mutating plans, validates revision/confirmation/windowRef, executes dedicated enter/exit transactions and rollback, emits text and synapse.workspaces.*/v1 JSON." "src/main.c"
                stateStore = component "Topology State & Config Store" "Acquires flock on topology.json.lock, parses/validates state v1/v2/v3 with canonical downgrade, renders 45-synapse-workspaces.conf, verifies via Hyprland --verify-config, and publishes atomically." "src/state.c"
                backendAdapter = component "Compositor & Shell Adapter" "Runs bounded direct-argv subprocesses (2 s timeout, 256 KiB cap), parses hyprctl JSON, computes FNV-1a w-<hex> windowRefs, probes hl.dsp.no_op() for Lua vs legacy dispatch, calls qs IPC." "src/backend.c"
                reconciler = component "Dedicated Session Reconciler" "Independently re-verifies every dedicated session under lock, returns focus to parent base when needed, fails closed on moved/foreign occupancy, removes closed sessions in one atomic revision." "src/reconcile.c"
                eventWatcher = component "Event Stream Watcher" "Holds single-instance watch.lock, streams 4 KiB-bounded lines from Hyprland .socket2.sock without logging payloads, settles 50 ms, triggers reconciler." "src/watch.c"
                sharedLibs = component "libsynapse-core & libjson-c" "Shared C17 runtime utilities (XDG paths, atomic writes, safe file read, JSON escaping) and strict json-c parser/serializer." "External Libraries"
            }
        }

        desktopUser -> synapseWorkspaces "Invokes status, plan/apply, activate, navigate, reconcile, watch" "CLI / stdin-stdout"
        desktopUser -> gestureBroker "Performs 3-finger gestures and Super+F keybindings" "Input events"
        desktopUser -> quickshell "Views bar, workspace overview, and transition feedback" "Wayland UI"

        gestureBroker -> synapseWorkspaces "Runs navigate, activate, plan/apply dedicated-fullscreen, overview" "Direct argv / JSON"
        quickshell -> synapseWorkspaces "Queries status --format json and invokes plan/apply" "Direct argv / JSON"
        synapseSurface -> synapseWorkspaces "Calls overview dismiss before revealing drawers" "Direct argv / exit status"
        synapseWorkspaces -> quickshell "Triggers overview show/hide/dismiss and best-effort vertical transition feedback" "qs -c synapse ipc call"
        synapseWorkspaces -> hyprland "Queries JSON state, probes Lua dispatch, sends bounded dispatches, verifies/reloads config, reads .socket2.sock" "hyprctl / Hyprland / AF_UNIX"
        synapseWorkspaces -> xdgStorage "Reads/writes topology.json (v1-v3), 45-synapse-workspaces.conf, and flock lock files" "POSIX file I/O (mode 0600)"

        cliCoordinator -> stateStore "Loads/saves topology, acquires lock, renders/applies config"
        cliCoordinator -> backendAdapter "Snapshots compositor, queries active window, dispatches actions, calls qs IPC"
        cliCoordinator -> reconciler "Dispatches manual reconcile command"
        cliCoordinator -> eventWatcher "Dispatches watch [--once] and reads watcherRunning status"
        eventWatcher -> reconciler "Invokes sw_dedicated_reconcile on startup and relevant socket events"
        reconciler -> stateStore "Acquires topology lock, loads/saves topology, projects config"
        reconciler -> backendAdapter "Loads snapshots, resolves windowRef via clients, activates parent base"
        stateStore -> backendAdapter "Calls Hyprland --verify-config and hyprctl reload"
        stateStore -> sharedLibs "Uses XDG helpers, atomic writes, json-c"
        backendAdapter -> sharedLibs "Uses json-c tokener and synapse_json_string"
        cliCoordinator -> sharedLibs "Uses synapse_json_string"

        backendAdapter -> hyprland "Executes hyprctl and Hyprland --verify-config with direct argv" "fork/exec pipe"
        backendAdapter -> quickshell "Executes qs -c synapse ipc call" "fork/exec pipe"
        eventWatcher -> hyprland "Streams compositor events" "AF_UNIX .socket2.sock"
        stateStore -> xdgStorage "Locks and atomically writes topology.json and 45-synapse-workspaces.conf" "POSIX flock + rename"
        eventWatcher -> xdgStorage "Holds non-blocking exclusive watch.lock" "POSIX flock"

        deploymentEnvironment "SynapseLinuxHost" {
            host = deploymentNode "Synapse Linux Desktop Host" "x86-64 baseline Linux workstation running a single user session" "Linux / Wayland (or Headless)" {
                packageTree = deploymentNode "System Package Tree (/usr)" "Read-only installed package files (PIE, RELRO+NOW, FORTIFY=3)" "Filesystem" {
                    containerInstance cliCore
                }
                userSession = deploymentNode "Graphical User Session" "Active Hyprland compositor + single-instance watch daemon + optional Quickshell host" "Wayland Session" {
                    hyprProc = infrastructureNode "Hyprland Compositor" "Sources 45-synapse-workspaces.conf, spawns exec-once watcher, exposes .socket2.sock" "Wayland / Native-Lua or Legacy"
                    qsProc = infrastructureNode "Quickshell (qs -c synapse)" "Optional presentation host for overview and transition feedback" "Qt/QML IPC"
                }
                xdgState = deploymentNode "XDG State & Config Directories" "$XDG_STATE_HOME (topology.json, .lock) and $XDG_CONFIG_HOME (45-synapse-workspaces.conf), mode 0600" "POSIX Filesystem"
                xdgRuntime = deploymentNode "XDG Runtime Directory" "$XDG_RUNTIME_DIR/synapse-workspaces/watch.lock and hypr/<sig>/.socket2.sock" "tmpfs"
            }
        }
    }

    views {
        systemContext synapseWorkspaces "SystemContext" "C4 Level 1 — System Context for synapse-workspaces" {
            include *
            autoLayout
        }

        component cliCore "Components" "C4 Level 3 — Internal Building Blocks of synapse-workspaces" {
            include *
            autoLayout
        }

        dynamic cliCore "DedicatedFullscreenEnter" "Guarded dedicated fullscreen enter transaction with rollback boundary" {
            desktopUser -> cliCoordinator "1. plan dedicated-fullscreen --format json"
            cliCoordinator -> stateStore "2. Load durable topology revision"
            cliCoordinator -> backendAdapter "3. Snapshot workspaces/monitors and activewindow -> opaque w-<hex>"
            desktopUser -> cliCoordinator "4. apply dedicated-fullscreen --window-ref --revision --confirm"
            cliCoordinator -> stateStore "5. Acquire flock, re-verify revision, save v2/v3 state + apply config"
            cliCoordinator -> backendAdapter "6. Probe hl.dsp.no_op(), move -> activate -> focus -> fullscreen -> verify"
            autoLayout
        }

        deployment synapseWorkspaces "SynapseLinuxHost" "Deployment" "C4 Deployment — Package, XDG Files, and Session Runtime" {
            include *
            autoLayout
        }
    }
}
