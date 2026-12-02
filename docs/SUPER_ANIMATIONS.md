# Super Animations (`.sta`) — design draft (0.4 track)

**Status:** design/preparation only. Not implemented in 0.32/0.33 runtime yet. Paper will gain full physical effects progressively over 0.4.

## Goal

"Super animations" are **precompiled animations shipped alongside a `.sth` theme** to achieve high-fidelity, repeatable motion and material effects (e.g. **realistic paper folding**, page turns, creases, ink settling) with **physics-driven behavior** and an optional **3D variant**.

They are separate from simple procedural cursor/UI tweens: super animations are authored/baked ahead of time so the OS can play them with predictable quality ("surexpect") and low runtime ambiguity.

## Concept

- **Theme pairing:** a theme may reference one or more super-animation assets, stored next to the `.sth` (e.g. `themes/paper.sth` + `themes/paper/fold.sta`, `themes/paper/turn.sta`).
- **Precompiled:** assets are compiled offline into a compact runtime-ready blob (keyframes/curves/baked transforms/physics parameters/state machines), not interpreted as ad-hoc scripts at play time.
- **2D and 3D forms:**
  - **2D:** sprite/mesh-like quads, layered surfaces, UV/texture transforms, opacity/lighting hints suitable for the software compositor.
  - **3D:** mesh/patch data with folds, bend angles, normals/lighting hints, and camera/projection parameters for GPU/virgl-accelerated paths when available (with 2D fallback).
- **Physics:** animations can carry physical parameters (stiffness, damping, mass distribution, fold resistance, gravity/wind hints, collision/crease constraints) so playback can be driven or modulated by interaction (drag speed, pointer force, scroll velocity) rather than being purely time-linear.
- **Use cases (Paper-first):** paper fold/unfold, page curl/turn, stack lift/drop, crease formation, cut-shadow response, ink/surface micro-motion, tactile UI feedback.

## Proposed file model (draft)

- **Extension:** `.sta` (super/theme animation), precompiled/binary.
- **Header (illustrative):** magic, version, flags (`HAS_2D`, `HAS_3D`, `HAS_PHYSICS`), duration/timeline info, chunk table.
- **Chunks (illustrative):**
  - `META`: name, target/theme id, authoring provenance.
  - `TL2D` / `TL3D`: timelines, tracks, keyframes, interpolation/curves.
  - `GEOM`: 2D layers/quads or 3D patches/mesh strips, fold lines/hinges.
  - `PHYS`: physics/material params and constraints (per-fold/per-sheet).
  - `BIND`: hooks/triggers (e.g. `on_login`, `on_window_open`, `on_page_turn`, cursor/gesture events).
  - `FALL`: fallback/reduced-quality variant for software-only rendering.
- **Determinism & safety:** bounded sizes, validated offsets/counts, no executable code in assets.

## `.sth` integration (planned)

Example direction (not yet parsed/implemented):

```ini
[super_anim]
fold=paper/fold.sta
login_reveal=paper/login_reveal.sta
quality=auto   # auto|full|reduced
physics=on
```

Themes without super animations continue to use existing procedural animations/effects.

## Runtime integration (planned)

- Loader/validator for `.sta` assets with strict bounds checks.
- Player integrated with desktop/compositor tick and input events; ability to blend with procedural effects without cancelling unrelated animations.
- Physics step (fixed or frame-tied) feeding 2D/3D deformation parameters.
- 3D path via virtio-gpu/virgl when available; automatic fallback to 2D/prebaked frames on software paths.
- Tooling (future): authoring/export pipeline and precompiler to produce `.sta` from source rigs/simulations.

## Rollout (progressive)

1. **0.33:** format/spec refinement, theme key naming, loader/validation scaffolding, simple 2D precompiled playback hooks.
2. **0.4:** Paper-focused super animations (fold/curl/turn/crease), physics modulation, 3D variants where GPU path exists, iterative realism/performance tuning.

This document is a living draft and will evolve with implementation constraints and rendering backend capabilities.
