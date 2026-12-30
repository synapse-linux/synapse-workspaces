<!-- SPDX-License-Identifier: MIT -->
# Synapse Workspaces agent contract

- The authoritative topology and mutation core is C17 and remains useful without Wayland.
- The topology contains exactly four horizontal bases. Optional desktops are ordered vertical children of one stable base.
- Hyprland workspace numbers and the Quickshell bar are projections, never topology authority.
- Persistent topology changes require non-mutating plan and exact apply confirmation with revision checks.
- Focus navigation is a bounded, non-persistent semantic action and may dispatch only validated base or broker-owned child identities.
- Child ids and Hyprland names are generated locally; labels, commands and workspace names are never shell-evaluated.
- State/config writes are atomic, symlink-safe, bounded, mode 0600 and protected by a process lock.
- Subprocesses use direct argv, bounded output and timeouts. Never invoke a shell.
- JSON schemas use `synapse.workspaces.* /v1`; human text is never parsed by GUI clients.
- Status remains available headlessly and reports backend availability explicitly.
- Empty ephemeral children may be removed; persistent or occupied children require an explicit reviewed plan.
- Each dedicated-fullscreen transaction may act only on a revalidated opaque active-window reference from a base, creates one purpose-marked ephemeral child, and restores that exact window to the source base before removing that child.
- Multiple dedicated sessions may coexist across or within bases, bounded by the ordinary per-base and total child limits; ownership, exit and cleanup remain session-local.
- The visible dedicated-enter plan must disclose and authorize its one bounded close cleanup.
- Close recovery may remove only independently verified owned dedicated children after each exact window is confirmed absent and each child is empty and inactive; moved owned windows and foreign occupancy fail closed without blocking unrelated safe cleanup.
- The event watcher is single-instance, bounded and foreground-owned; raw compositor event payloads are never logged or persisted.
- Window titles, classes and application-provided strings never enter compositor commands, confirmations, logs or status JSON.
- Exactly four base workspaces remain persistent and gesture-created horizontal workspaces remain disabled.
- Three-finger horizontal navigation belongs to bases; three-finger vertical navigation belongs to base/child topology; four-finger vertical gestures remain owned by `synapse-surface`.
- Never restart Hyprland, change Wi-Fi, terminate unrelated windows or disrupt Harness sessions during development.
- Build with strict GCC, Clang, ASan/UBSan, GCC analyzer and x86-64-baseline gates before release.
