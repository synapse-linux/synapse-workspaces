<!-- SPDX-License-Identifier: MIT -->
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
  "dedicatedFullscreens": [],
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
base. Other dedicated sessions do not block it. Exit is ready only when the
current child is dedicated and its exact owned window is the sole fullscreen
window there. Multiple sessions may coexist across or within bases up to the
ordinary child limits; each plan still affects exactly one session.

`status` retains the legacy `dedicatedFullscreen` summary for zero or one
session. With multiple sessions it reports `{"active":true,"count":N}`. The
additive `dedicatedFullscreens` array always provides bounded semantic
`base`/`childId` pairs and never includes window references.

## `synapse.workspaces.apply/v1`

Apply requires the same operands, `--revision` and exact `--confirm`. Dedicated
fullscreen additionally requires the opaque `--window-ref`; the active window
is re-read and compared immediately before mutation. Revision or window drift
exits with code 4. Missing optional compositor capability exits with code 3.
State/config publication is atomic and compositor/topology rollback is attempted
before an error is returned. A structurally valid failed dedicated apply adds one
locale-neutral `reasonId` from this bounded set:

- `synapse.workspaces.error.state-write`;
- `synapse.workspaces.error.config-apply`;
- `synapse.workspaces.error.move-window`;
- `synapse.workspaces.error.activate-workspace`;
- `synapse.workspaces.error.focus-window`;
- `synapse.workspaces.error.set-fullscreen`;
- `synapse.workspaces.error.verify-fullscreen`;
- `synapse.workspaces.error.unset-fullscreen`;
- `synapse.workspaces.error.verify-restoration`.

GUI clients map these identifiers to presentation text and never parse the
optional human `error` field.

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
`revision`, a bounded reason and, when one session is relevant, the generated
child id and base. For multi-session inspection it adds bounded `sessionCount`
and `cleanedCount`; it never reports stored window references or raw compositor
metadata.

The visible enter plan includes `arm owned close cleanup`; applying that exact
plan authorizes this one bounded terminal-path cleanup without a second prompt.
The action changes topology only after all of the following are re-read under
the topology lock for each candidate: the dedicated child is authoritative,
its exact opaque window reference is absent from the bounded clients inventory,
the child has no windows, and the child is inactive or its recorded parent was
successfully activated. Independently safe closed sessions are removed in one
atomic revision. An owned window moved elsewhere or foreign occupancy remains
untouched and does not block a different verified-safe session. Backend
unavailability exits with code 3 before topology mutation.

`watch` holds one user-runtime lock, consumes bounded Hyprland event lines and
invokes the same reconcile core. Event payloads, including raw addresses, are
never printed or persisted. `watch --once` exists for deterministic tests.

## Internal `synapse.workspaces.state/v1`–`v3`

The protected state file contains a revision, next generated ordinal and at
most 32 child records. Each child has a purpose. A dedicated-fullscreen child
is ephemeral and carries only one opaque window reference; raw addresses,
titles and application identifiers are omitted. The loader accepts v1 general
state and Alpha 4/5 v2 state containing exactly one dedicated session. Canonical
output is v1 with no dedicated session, v2 with exactly one, and v3 with two or
more. Duplicate ownership references and noncanonical session counts fail
closed. Returning from multiple to one or zero sessions automatically
downgrades the internal representation. This is not a GUI contract and must
never be edited as a substitute for plan/apply.
