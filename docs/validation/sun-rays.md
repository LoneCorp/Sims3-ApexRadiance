# Sun Rays: validation

The feature is described in [features/sun-rays.md](../features/sun-rays.md). In phase 1 it must:

- Register as an experimental feature, off by default, with the setting `intensity` under `[patches.SunRays]`.
- Install and uninstall with no effect on the game and no hook left behind.

## Automated tests

| Harness | Covers | Run | Needs |
|---|---|---|---|
| None yet | | | |

## Latest results

| Date | Commit | Harness | Result | Backend |
|---|---|---|---|---|
| 2026-12-13 | branch feature/sun-rays | None | Not built: the authoring environment has no MSVC | None |

## In-game test plan

1. Start the game with the branch build; open the log. **Expected:** the feature loads, `[SunRays]` appears only when the
   feature is turned on, no error.
2. Turn the feature on and off in the configuration. **Expected:** `Installed` and `Uninstalled` lines, no visual change.

## Confirmed in game

- Nothing yet.

## Open checks

- The phase 1 code has not been compiled. A build with Visual Studio 2022 and the checks in
  [CONTRIBUTING.md](../../CONTRIBUTING.md) are the first step.
