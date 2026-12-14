# Sun Rays

Sunlight through windows and glass doors lands on floors, objects and Sims as clear patches that show the window's
panes, in the sun's own colour, following the sun through the day. The game's own soft window glow is replaced by the
patches. In development: the build draws the patch of every glass pane and stops it at the lot's walls, roofs and floors (phase 3), and
this page also describes the planned behaviour.

## Status

| | |
|---|---|
| Availability | In development (phase 3: windows blocked by walls, roofs and floors; furniture and Sims do not block yet) |
| Default | Off |
| Menu | WORLD > Sun Rays ([ui.md](../ui.md)) |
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

1. **Openings from the glass.** The game gives every glass pane of a door, window or curtain wall a rectangular window
   light (type 7) with the pane's size and axes ([level-light-share.md](night-lighting/level-light-share.md), glass doors).
   Apex reads them with the lot's occluders (`LevelLightShare::ExportLotProxy`, `RtLampProxy::GlassPane`), so the patch takes the
   shape of whatever glass is built, curtain walls included, and the two faces' lights of one pane give one quad
   ([`features/sun_windows.h`](../../features/sun_windows.h)). A lot with no sized pane uses the openings of the story grids
   ([`features/wall_openings.h`](../../features/wall_openings.h)) instead; the setting `source` chooses. No draw-call guessing.
2. **Walls, roofs and floors.** The occluder lot's triangles are drawn once as depth from the sun into a 2048 x 2048 map
   ([`features/sun_map.h`](../../features/sun_map.h), tested offline); the shader compares each pixel's distance along the sun ray
   with that map. The map is drawn again only when the sun or the lot changes.
3. **Furniture and Sims.** A small sun-view depth map of casters only, so objects and Sims shade the patch.
4. **Drawing.** A post-scene effect that reconstructs the floor position from the shared depth and adds the sun's colour
   through the opening's pane layout.
5. **Glow.** Scale the window light objects' contribution at the source; a screen-space darkening is the fallback.

Phases: skeleton (done); plain windows (tested in game); walls, roofs and floors (written, not yet run); glow removal; caster map; muntins,
round windows, presets.

## Settings

| Menu label | TOML key | Type | Default | Range | Effect |
|---|---|---|---|---|---|
| Brightness | `intensity` | float | 1.2 | 0 to 6 | Patch brightness. The patch colour follows the sun's height: orange near the horizon, gold at mid height, near white high up |
| Reach (Advanced) | `reach` | float | 6 | 1 to 20 m | How far behind a window the patch can land. A cap on the patch's length; the wall test does the rest |
| Window shapes (Advanced) | `source` | enum | Glass panes | Glass panes, Wall openings | Where the window shapes come from |
| Show window bars | `paneBars` | bool | true | | Dark bars between a window's panes inside each patch. Each window is divided into whole panes of about *Pane size*; the layout is a grid, not the window model's own bars (phase 6) |
| Pane size | `paneSize` | float | 0.5 | 0.2 to 1.2 m | About how wide and high one pane is |
| Bar thickness | `barWidth` | float | 0.05 | 0.01 to 0.15 m | How thick a bar is |
| Window glow | `windowGlow` | float | 1.0 | 0 to 1 | The share of the game's own soft window light (window light types 7 and 8) the room solves keep; changing it relights the rooms |
| Walls block the sun | `blockByWalls` | bool | true | | The lot's walls, roofs and floors stop the sun |
| Edge softness | `softEdge` | float | 0.05 | 0.01 to 0.3 m | Softness of the patch's border |

## Compatibility and interactions

- Shares the story grids and light blockers of [Night Lighting](night-lighting/README.md); acts by day only.
- Runs in the post-scene chain with [Ambient Occlusion](ambient-occlusion.md) and [Depth Blur](depth-blur.md); its order
  relative to them is not decided.

## Limitations

- No furniture or Sims test yet, and the game's own window glow stays under the patch.
- The wall test uses the occluder lot's walls, roofs and floors only; ground outside the lot's mesh is always in the sun.
- Round windows (type 8) and skylights are not drawn from panes; a lot with only those uses the wall openings.
- Up to 40 openings are drawn (the shader must stay under the ps_3_0 constant limit); the nearest are not preferred, so a lot with more shows the first 40 read.

## Technical reference

Post-scene effect `PostScene::kSunRays` (15, after Ambient Occlusion); one ps_3_0 shader through `ShaderCache`, blend
`dst x patch + dst`, then the same patch added once more at 12 % so a dark floor shows it too; `RtOutdoorLamps::ProxyLot` gives the lot. The sun direction is the one the game's scene shaders light with (pixel c1 of the passes that set c0 as the sun colour, kept only with a bearing within about 6 degrees of the sky's); the sky object's field (`sky+0x6B0`, sign made upward) gives the bearing and is the fallback. On one test lot at one moment the sky field read 16 degrees of height and the shaders 46 degrees at the same bearing, which moved every patch too far from its window. Unverified and to be captured before code depends on them: the light colour (`sky+0x800`); that a type 7 window light's rectangle is the glass and not a larger daylight patch; the shader pair of the game's window glow draw; whether the window glass texture's alpha carries the pane
layout; whether the glow can be scaled at the window light objects; the cost of drawing casters on a large lot.

## Window probe (temporary)

`features/window_probe.h` logs the game's window and glass door draws (the shader ids a window mod found, unverified here):
the first 60 draws with the object matrix, and a character picture of the first 12 different meshes seen from the front.
It changes nothing that is drawn. Its purpose is to learn whether each window's own mesh (frame and bars) can be read at the
draw and turned into a pane mask matched to the opening, so the pane grid settings can go. Remove it once that is settled.

## Rejected approaches

- A port of the standalone mod's mid-frame draw injection and private depth replay: Apex has the shared depth, camera
  and post-scene chain, and the story grids give the openings exactly.

## See also

- [Validation](../validation/sun-rays.md)
