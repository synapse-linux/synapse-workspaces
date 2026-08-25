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
  "configManaged": true,
  "baseCount": 4,
  "current": {"kind": "child", "base": 2, "childId": "b2-c1"},
  "bases": [
    {"id": 1, "workspace": "1", "present": true, "windows": 1, "children": []},
    {"id": 2, "workspace": "2", "present": true, "windows": 0,
     "children": [{"id": "b2-c1", "workspace": "synapse-child-b2-c1",
                    "lifetime": "ephemeral", "present": true, "windows": 0}]}
  ],
  "childCount": 1,
  "limits": {"bases": 4, "childrenTotal": 32, "childrenPerBase": 8}
}
```

## `synapse.workspaces.plan/v1`

Non-mutating plans exist for `ensure-bases`, `create-child` and `remove-child`.
They include readiness, expected revision, bounded effects and an exact
confirmation token. Removal is not ready while the child is active, occupied,
or cannot be observed safely.

## `synapse.workspaces.apply/v1`

Apply requires the same operands, `--revision` and exact `--confirm`. Revision
drift exits with code 4. Missing optional compositor capability exits with code
3. State/config publication is atomic and rollback is attempted before an error
is returned.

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

## Internal `synapse.workspaces.state/v1`

The protected state file contains a revision, next generated ordinal and at
most 32 child records. It is not a GUI contract and must never be edited as a
substitute for plan/apply.
