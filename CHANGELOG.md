<!-- SPDX-License-Identifier: MIT -->
# Changelog

## Source packaging revision — unreleased

- Migrate reviewed first-party source to MIT, add license authority and source
  distribution checks, and retain the selected topology/dispatch contracts.

## 0.1.0-alpha.7

- Auto-detect native-Lua Hyprland with a typed no-op dispatcher probe.
- Use fixed typed Lua dispatch expressions for workspace activation, exact-window movement, focus and fullscreen while retaining legacy compatibility.
- Require exact `ok` acknowledgement from compositor mutation dispatches.
- Report bounded locale-neutral `reasonId` values for dedicated transition failures.
- Add complete native-Lua dedicated enter/exit fixture coverage.

## 0.1.0-alpha.6

- Allow independently owned dedicated fullscreen sessions across and within bases.
- Keep each enter, exit and close cleanup revision-checked and session-local.
- Add canonical internal state v3 only while multiple dedicated sessions exist.
- Reconcile multiple safely closed sessions atomically without exposing window references.
- Retain moved or foreign-occupied sessions without blocking unrelated safe cleanup.

## 0.1.0-alpha.5

- Add idempotent dedicated-session reconciliation after an owned window closes.
- Add a single-instance bounded Hyprland event watcher with direct Unix-socket I/O.
- Return to the recorded parent and remove only the owned empty, inactive child.
- Fail closed when the owned window moved or foreign occupancy remains.
- Keep raw compositor event payloads and addresses out of JSON and logs.

## 0.1.0-alpha.4

- Add guarded dedicated fullscreen enter/exit over an ephemeral vertical child.
- Revalidate an opaque active-window reference and topology revision at apply.
- Restore the exact managed window to its base and remove the empty child.
- Add internal state v2 child purposes with legacy v1 read compatibility.

## 0.1.0-alpha.3

- Emit bounded best-effort Quickshell transition feedback after successful
  vertical navigation.
- Keep navigation successful when the optional visual provider is unavailable.

## 0.1.0-alpha.2

- Add an atomic overview `dismiss` action that reports whether an open overview
  was actually closed.
- Let gesture brokers close the overview before revealing another surface.

## 0.1.0-alpha.1

- Add the independent C17 workspace topology authority.
- Define four persistent horizontal bases and bounded vertical children.
- Add versioned status, plan, apply and semantic action JSON contracts.
- Add revision-checked atomic state/config writes and direct Hyprland argv integration.
- Add bounded direct Quickshell overview show/hide delegation.
