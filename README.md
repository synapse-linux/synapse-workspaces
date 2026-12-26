<!-- SPDX-License-Identifier: MIT -->
# synapse-workspaces

[![License: MIT](https://img.shields.io/badge/license-MIT-blue)](LICENSE)

`synapse-workspaces` (`0.1.0-alpha.7`, MIT source candidate) is the C17
workspace topology authority for Synapse Linux desktops. It maintains four
persistent horizontal base desktops (`base:1`–`base:4`) and bounded, ordered
vertical children without treating Hyprland workspace numbers or Quickshell UI
state as authoritative.

```text
base:1 — base:2 — base:3 — base:4
           |
         b2-c1
           |
         b2-c2
```

## Key Features

- **Fixed bases, bounded vertical children** — 4 persistent horizontal bases,
  up to 8 children per base and 32 children total, with locally generated child
  IDs (`b<base>-c<ordinal>`) and workspace names (`synapse-child-b<base>-c<ordinal>`).
- **Revision-checked plan/apply** — persistent mutations (`ensure-bases`,
  `create-child`, `remove-child`, `dedicated-fullscreen`) require a
  non-mutating `plan` and an `apply` with exact `--revision` and `--confirm`.
- **Concurrent dedicated fullscreen** — enters/exits isolated ephemeral
  fullscreen children across or within bases using opaque `w-<hex>` window
  references, rollback on failure, and bounded locale-neutral `reasonId` codes.
- **Event-driven close reconciliation** — single-instance C `watch` daemon over
  Hyprland's `.socket2.sock` and idempotent `reconcile` clean up closed
  dedicated sessions atomically without logging raw payloads or window titles.
- **Native-Lua and legacy Hyprland dispatch** — probes `hl.dsp.no_op()` once
  per process to select bounded native-Lua or legacy argv dispatchers and
  requires exact `ok` acknowledgement.
- **Headless-safe, versioned JSON contracts** — `status --format json` works
  without Wayland (`backendAvailable:false`); all schemas follow
  `synapse.workspaces.*/v1`.

## Quick Start

### Prerequisites

- C17 compiler (`gcc` or `clang`), `pkg-config`, `make`
- `synapse-core` (`libsynapse-core`) and `json-c`
- Optional runtime session: Hyprland (`hyprctl`, `Hyprland`) and Quickshell (`qs`)

### Build, Test, and Install

```sh
make
make test
make install DESTDIR="$PWD/pkg" PREFIX=/usr
```

### Basic CLI Usage

```sh
synapse-workspaces status --format json
synapse-workspaces plan ensure-bases --format json
synapse-workspaces apply ensure-bases \
  --revision 0 --confirm ensure-bases:r0 --format json

synapse-workspaces plan create-child --base 2 --lifetime ephemeral --format json
synapse-workspaces navigate down --format json
synapse-workspaces activate base:1 --format json
synapse-workspaces reconcile --format json
```

Authoritative state defaults to
`$XDG_STATE_HOME/synapse/workspaces/topology.json` and the verified Hyprland
projection to `$XDG_CONFIG_HOME/hypr/conf.d/45-synapse-workspaces.conf` (both
mode `0600`, lock-protected, and written atomically).

## Documentation

- **[User Manual](docs/usermanual/index.adoc)** — end-user guide covering the
  4-base × vertical-child model, 3-finger gestures, `Super+F` concurrent
  dedicated fullscreen, `watch`/`reconcile`, configuration/state files, and
  troubleshooting.
- **[Architecture Documentation (arc42)](docs/arc42/arc42-template.adoc)** —
  full 12-section architecture specification with C4 views, ADRs, quality
  requirements, risks/technical debt, glossary, and appendices (linking
  [JSON Contracts](docs/json-contracts.md),
  [License Authority](docs/LICENSE-AUTHORITY.md),
  [Changelog](CHANGELOG.md), and [Agent Contract](AGENTS.md)).

## Contributing

Follow the repository engineering and safety rules in [AGENTS.md](AGENTS.md)
and the Synapse Git Flow branching workflow (`feature/*` from and to
`develop`; `main` tracks accepted releases only).

## License

First-party source is licensed under the [MIT License](LICENSE). See
[docs/LICENSE-AUTHORITY.md](docs/LICENSE-AUTHORITY.md) for provenance and
dependency license boundaries.
