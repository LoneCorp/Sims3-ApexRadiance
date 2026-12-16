# Sun Rays: validation

The feature is described in [features/sun-rays.md](../features/sun-rays.md). It must:

- Register as an experimental feature, off by default, with its settings under `[patches.SunRays]`.
- Install and uninstall leaving no hook, shader or depth request behind.
- Draw a patch only where the ray from a surface toward the sun crosses a window's or a glass door's opening, in front of
  it, within `reach`, with the same result on the CPU reference as in the shader.
- Stop the patch at walls, roofs, floors, furniture and Sims, and show a Sim's shadow in it.
- Draw nothing in the map view's frozen frames or with no readable scene depth; at night draw the moon's patches, and none
  where a lamp lights the room.
- Leave the pie menu and the portraits as they are with the feature on.

## Automated tests

| Harness | Covers | Run | Needs |
|---|---|---|---|
| [`tools/sun_windows_test`](../../tools/sun_windows_test/sun_windows_test.cpp) | Pane and wall-opening quads, the two-face merge, skylights left out, rigid lot matrices, the shader's packed form against the reference | `g++ -std=c++20 -D__forceinline="inline" -I features -I framework tools/sun_windows_test/sun_windows_test.cpp` | None |
| [`tools/i18n_check`](../../tools/i18n_check/i18n_check.cpp) | Every Sun Rays text has its four-language entry and a pair in each of the other 17 languages | See its header | None |

## Latest results

| Date | Build | Check | Result | Setup |
|---|---|---|---|---|
| 2026-12-15 | Public build of the feature branch | Game, by hand | Passes the in-game checks below, one lot at a time | Steam 1.67.2 with the RTX Remix bridge |
| 2026-12-15 | Public build of the feature branch | `i18n_check` | OK, every text translated in all languages | None (CPU) |

## In-game checks

Run on a lot with several windows and glass doors, by day and by night, with the Sun Rays page of the menu
(Ctrl+Shift+F11).

1. Turn the feature on. **Expected:** the log shows `[SunRays] Installed`, then `N glass panes and M wall openings read`,
   then a sun line (direction, colour, night level).
2. Look at a window from inside in the morning. **Expected:** a bright patch in the sun's colour on the floor behind it,
   with the window's panes and bars in it, moving with the sun.
3. Look at a glass door. **Expected:** only the door's glass lights the floor, with the pane bars in the patch.
4. Place a roof or a deck outside a window. **Expected:** the part of the patch the roof shades is cut.
5. Walk a Sim and place furniture in a patch. **Expected:** both shade the patch and the Sim's shadow follows.
6. Switch Light shafts, Window light and the dust and sway sliders on and off. **Expected:** each changes only its own part.
7. Switch Window light on and move its softness, stretch and warmth sliders, with two windows close together. **Expected:** the glow spreads further along the sun's path with stretch, turns golden with warmth, and where two glows meet they blend into one shape without a brighter seam. Not yet checked in game.
8. At night. **Expected:** the moon's patches show where no lamp is lit; a lit room removes them and its windows throw the
   lamp light outside. The light shafts of a lit room are gone too.
9. Open a pie menu and a Sim portrait. **Expected:** nothing larger or smaller than with the feature off.
10. Turn the feature off. **Expected:** the picture returns to the game's own, no log error.

## Confirmed in game

- Patches, edge softness, patch length, light shafts, dust and sway, window light and lamp light outside work as described.
- Lit rooms at night remove the moon's patches and shafts.
- The pie menu and portraits are unchanged with the feature on.
- Glass doors light the floor, with their pane bars, when the sun is not shaded by something close outside the door.
- With the patch drawn once and the light shafts at half size, a busy lot runs at about 35 frames per second on the test
  machine, against about 15 before.

## Open checks

- Doors built as one piece with their side windows are read as one glass area; some such doors are not picked up on every
  lot. The log's `glass door draws` line counts why a door draw was turned down.
- A door's shadow check uses the game's shadow map a short way outside the door; a deck or posts close outside can cut a
  whole door's patch.
- Only the RTX Remix bridge on one machine has been tried. Other graphics paths are untested.
- Round windows, skylights and more than 40 openings at once are not supported.
