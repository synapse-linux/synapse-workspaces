# JSON contracts

GUI consumers must request JSON explicitly and reject unknown schema majors.
Human-readable output is not an API fallback.

## `synapse.workspaces.status/v1`

Reports the durable revision, backend/config availability, current semantic
location, four fixed bases, ordered children, observed window counts and hard
limits. Child ids and names are generated locally. Window titles, paths and
application identifiers are not included.

```json
{
  "schema": "synapse.workspaces.status/v1",
  "revision": 2,
  "backendAvailable": true,
  "watcherRunning": true,
  "configManaged": true,
  "baseCount": 4,
  "current": {"kind": "child", "base": 2, "childId": "b2-c1"},
  "bases": [
    {"id": 1, "workspace": "1", "present": true, "windows": 1, "children": []},
    {"id": 2, "workspace": "2", "present": true, "windows": 0,
     "children": [{"id": "b2-c1", "workspace": "synapse-child-b2-c1",
                    "lifetime": "ephemeral", "purpose": "general",
                    "present": true, "windows": 0}]}
  ],
  "childCount": 1,
  "dedicatedFullscreen": {"active": false},
  "limits": {"bases": 4, "childrenTotal": 32, "childrenPerBase": 8}
}
```

## `synapse.workspaces.plan/v1`

Non-mutating plans exist for `ensure-bases`, `create-child`, `remove-child` and
`dedicated-fullscreen`. They include readiness, expected revision, bounded
effects and an exact confirmation token. Removal is not ready while the child
is active, occupied, or cannot be observed safely.

A dedicated-fullscreen plan reports `operation` (`enter` or `exit`), an opaque
bounded `windowRef`, the generated child and semantic source/target. Enter is
ready only for one mapped, unpinned, non-fullscreen active normal window on a
base. Exit is ready only when that exact window is the sole fullscreen window
in the broker-owned dedicated child. Only one such child may exist.

## `synapse.workspaces.apply/v1`

Apply requires the same operands, `--revision` and exact `--confirm`. Dedicated
fullscreen additionally requires the opaque `--window-ref`; the active window
is re-read and compared immediately before mutation. Revision or window drift
exits with code 4. Missing optional compositor capability exits with code 3.
State/config publication is atomic and compositor/topology rollback is attempted
before an error is returned.

## `synapse.workspaces.action/v1`

`activate`, `navigate` and `overview` are non-persistent interaction actions.
Targets are limited to `base:1` through `base:4` or ids present in authoritative
state. Vertical navigation returns `changed:false,reason:"boundary"` at a
topology edge, making gesture invocation idempotent. Overview show/hide/dismiss
uses fixed direct Quickshell IPC argv. `dismiss` closes only an open overview,
returns `changed:false` with exit 1 when there is nothing to close, and lets a
gesture broker avoid revealing another surface on the same gesture. Missing
provider capability returns exit 3. Successful vertical navigation also reports
`visualFeedback:true|false`; feedback is best-effort and never turns a completed
workspace switch into an error.

## `synapse.workspaces.reconcile/v1`

`reconcile` is an idempotent owned-session cleanup action. It reports `changed`,
`revision`, a bounded reason and, when relevant, the generated child id and base.
It never reports the stored window reference or raw compositor metadata.

The visible enter plan includes `arm owned close cleanup`; applying that exact
plan authorizes this one bounded terminal-path cleanup without a second prompt.
The action changes topology only after all of the following are re-read under
the topology lock: a dedicated child is authoritative, its exact opaque window
reference is absent from the bounded clients inventory, the child has no
windows, and the child is inactive or its recorded parent was successfully
activated. It then increments the revision and publishes v1 state/config
atomically. An owned window moved elsewhere or foreign occupancy exits with code
4 and remains untouched. Backend unavailability exits with code 3.

`watch` holds one user-runtime lock, consumes bounded Hyprland event lines and
invokes the same reconcile core. Event payloads, including raw addresses, are
never printed or persisted. `watch --once` exists for deterministic tests.

## Internal `synapse.workspaces.state/v2`

The protected state file contains a revision, next generated ordinal and at
most 32 child records. Each child has a purpose. A dedicated-fullscreen child
is ephemeral and carries only an opaque window reference; raw addresses, titles
and application identifiers are omitted. The loader accepts legacy v1 state as
general children. State is rendered as v2 only while dedicated metadata exists
and returns to v1 after a successful exit, preserving rollback compatibility.
This is not a GUI contract and must never be edited as a substitute for
plan/apply.
