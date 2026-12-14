# Sun Rays

Sunlight through windows and glass doors lands on floors, objects and Sims as clear patches that show the window's
panes, in the sun's own colour, following the sun through the day. The game's own soft window glow is replaced by the
patches. In development: this page describes the planned behaviour, and the build so far registers the feature and draws
nothing.

## Status

| | |
|---|---|
| Availability | In development (phase 1: registration and settings only) |
| Default | Off |
| Menu | None yet; the card comes with the first phase that draws |
| Configuration | `[patches.SunRays]` in `ApexRadiance.toml` |
| Source | [`patches/sun_rays_patch.cpp`](../../patches/sun_rays_patch.cpp) |

## The problem

By day the game lights a room through a window with a soft glow that has no shape: no pane bars, no patch on the floor,
no shadow of a chair or a Sim inside it. A window under a roof's shadow glows as brightly as one in full sun, because the
glow comes from window light objects (types 7 and 8, [light-objects-and-rigs.md](../engine/light-objects-and-rigs.md)) that
follow the sky and not the sun's path into the house. The game's sun shadow map has no holes at windows, so it cannot show
where the sun enters.

## How Apex Radiance solves it

Planned design (unverified items are marked in the proposal below):

1. **Openings from game data.** Each door, window and arch comes from the story grids that Night Lighting keeps
   ([`features/wall_openings.h`](../../features/wall_openings.h)), with its kind, sill, head and glass flag. No draw-call
   guessing.
2. **Roof and overhang test.** One sample of the game's sun shadow map at the opening plane, so the patch agrees with the
   shadow on the outside of the house.
3. **Furniture and Sims.** A small sun-view depth map of casters only, so objects and Sims shade the patch.
4. **Drawing.** A post-scene effect that reconstructs the floor position from the shared depth and adds the sun's colour
   through the opening's pane layout.
5. **Glow.** Scale the window light objects' contribution at the source; a screen-space darkening is the fallback.

Phases: skeleton; plain windows without occlusion; roof test; glow removal; caster map; doors, pane layout, presets.

## Settings

| Menu label | TOML key | Type | Default | Range | Effect |
|---|---|---|---|---|---|
| None yet | `intensity` | float | 1.0 | 0 to 2 | Patch brightness. The patch colour is the sun's own and is not changed by it. Not used in phase 1 |

## Compatibility and interactions

- Shares the story grids and light blockers of [Night Lighting](night-lighting/README.md); acts by day only.
- Runs in the post-scene chain with [Ambient Occlusion](ambient-occlusion.md) and [Depth Blur](depth-blur.md); its order
  relative to them is not decided.

## Limitations

- Phase 1 draws nothing.

## Technical reference

Hooks: none in phase 1. Unverified and to be captured before code depends on them: the constant that holds the sun
direction; the shader pair of the game's window glow draw; whether the window glass texture's alpha carries the pane
layout; whether the glow can be scaled at the window light objects; the cost of drawing casters on a large lot.

## Rejected approaches

- A port of the standalone mod's mid-frame draw injection and private depth replay: Apex has the shared depth, camera
  and post-scene chain, and the story grids give the openings exactly.

## See also

- [Validation](../validation/sun-rays.md)
