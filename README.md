# synapse-workspaces

`synapse-workspaces` is the C17 topology authority for Synapse desktops. It
keeps exactly four horizontal base desktops and records bounded, ordered
vertical children without treating Hyprland workspace numbers or QML state as
authoritative.

```text
base:1 — base:2 — base:3 — base:4
           |
         b2-c1
           |
         b2-c2
```

## CLI

```sh
synapse-workspaces status --format json
synapse-workspaces plan ensure-bases --format json
synapse-workspaces apply ensure-bases \
  --revision 0 --confirm ensure-bases:r0 --format json

synapse-workspaces plan create-child \
  --base 2 --lifetime ephemeral --format json
synapse-workspaces apply create-child \
  --base 2 --lifetime ephemeral --revision 1 \
  --confirm create-child:b2:ephemeral:r1 --format json

synapse-workspaces navigate up --format json
synapse-workspaces navigate down --format json
synapse-workspaces activate base:3 --format json
synapse-workspaces overview show --format json
synapse-workspaces overview dismiss --format json

synapse-workspaces plan dedicated-fullscreen --format json
synapse-workspaces apply dedicated-fullscreen \
  --window-ref w-0123456789abcdef --revision 5 \
  --confirm dedicated-fullscreen:enter:w-0123456789abcdef:b1-c3:r5 \
  --format json
synapse-workspaces reconcile --format json
synapse-workspaces watch --format json
```

Topology mutations use revision-checked plan/apply. Focus navigation is a
bounded semantic action over validated broker-owned targets. It never accepts
an arbitrary Hyprland dispatcher string.

## State and compositor projection

The default authoritative state is:

```text
$XDG_STATE_HOME/synapse/workspaces/topology.json
```

The generated Hyprland projection is:

```text
$XDG_CONFIG_HOME/hypr/conf.d/45-synapse-workspaces.conf
```

Both are mode `0600`, published atomically and protected by a process lock.
The generated fragment keeps bases 1–4 persistent, disables gesture-created
horizontal workspaces, starts one lock-protected event watcher and includes
persistent rules only for validated persistent child identities. Hyprland
configuration is verified before publication and restored if reload fails.

`status` still works without a graphical session. In that case it reports
`backendAvailable:false` while returning the durable topology.

## Limits

- 4 base desktops;
- 8 children per base;
- 32 children total;
- generated child ids and workspace names only;
- 64 KiB topology-state input;
- 256 KiB backend output;
- 2 second Hyprland subprocess timeout;
- 4 KiB maximum compositor event line;
- one watcher per graphical runtime, with bounded reconnect delay.

## Alpha 5 boundary

Dedicated fullscreen remains revision- and active-window-checked. Entering
creates one ephemeral vertical child from a base, moves the exact active normal
window there and sets compositor fullscreen. Invoking the same contract from
that managed child restores the same window to its base and removes the empty
child. Only one dedicated session is allowed; titles never enter commands or
JSON.

Alpha 5 adds close recovery. A foreground C watcher consumes Hyprland's bounded
Unix-socket event stream without logging its payloads. After the owned window is
confirmed absent, `reconcile` activates the recorded parent when needed and
removes only the owned empty, inactive child. A moved owned window or foreign
occupancy is retained for review rather than guessed away.
