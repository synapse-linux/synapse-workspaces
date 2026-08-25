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
horizontal workspaces and includes persistent rules only for validated
persistent child identities. Hyprland configuration is verified before
publication and restored if reload fails.

`status` still works without a graphical session. In that case it reports
`backendAvailable:false` while returning the durable topology.

## Limits

- 4 base desktops;
- 8 children per base;
- 32 children total;
- generated child ids and workspace names only;
- 64 KiB topology-state input;
- 256 KiB backend output;
- 2 second Hyprland subprocess timeout.

## Alpha 3 boundary

Alpha 3 adds best-effort semantic transition feedback after successful vertical
navigation. Conditional overview dismissal still prevents a close gesture from
revealing another surface. This repository remains the topology and action
authority; Quickshell presentation, physical Mission Control binding,
dedicated-fullscreen transactions and automatic ephemeral cleanup remain
separate consumers.
