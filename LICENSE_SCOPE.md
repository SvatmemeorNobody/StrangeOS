# StrangeOS license scope

This file explains how the StrangeOS license is intended to be read in plain terms. If anything here conflicts with `LICENSE`, `LICENSE` wins.

## Two categories

### 1) Free to use (MIT carve-outs)

These parts are available under the MIT License as listed in `LICENSE` section 3:

- ExitBootServices (EBS) handling / boot handoff patterns
- PIT timer setup/use
- Threading/scheduler basics
- Boot flow / early boot bring-up patterns

You can use, modify, and redistribute these carve-outs under the MIT terms included in `LICENSE`. Keep the MIT notice with them.

### 2) Owner-managed, permission required

Everything else in StrangeOS that is owned by the StrangeOS owner is **not** a free-for-any-use codebase. This includes most of the kernel and other StrangeOS-owned code/assets unless marked otherwise.

For these parts, you must **ask the owner first and get explicit permission** before you:

- use, copy, modify, publish, distribute, sublicense, or sell the code
- base your own project/work off it
- ship a derivative that includes substantial StrangeOS-owned parts

You can ask nicely - permission may be granted - but it is not automatic.

## Third-party code

Third-party/vendored components keep their own licenses (for example BearSSL and other upstream code). Their licenses apply to those components.

## When unsure

If you are unsure whether a file/section is an MIT carve-out, owner-managed, or third-party, ask the owner before using it.