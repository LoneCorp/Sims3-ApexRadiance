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
   Roofs and overhangs also use the game's own sun shadow map: the pass reads its texture (the square depth texture of at least 2048 bound at sampler 5) and its world matrix (the shadow-receiving draws' vertex constants c0 to c2) from the frame's draws, and samples it at seven points along the sun's path behind each opening. Any blocked point cuts the patch. It follows the same setting as the walls. Unverified in game on Apex.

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
| Window glow | `windowGlow` | float | 1.0 | 0 to 1 | The share of the game's own soft window light (window light types 7 and 8) the room solves keep; changing it relights the rooms |
| Walls block the sun | `blockByWalls` | bool | true | | The lot's walls, roofs and floors stop the sun |
| Edge softness | `softEdge` | float | 0.05 | 0.01 to 0.3 m | Softness of the patch's border |
| Light shafts | `godrays` | bool | false | | A glow in the air along the sun's path from each window to its patch |
| Light shaft strength | `godraysStrength` | float | 0.25 | 0 to 1 | From very faint to nearly solid |
| Window light | `windowLight` | bool | false | | A soft glow round the sun's patches by day; moonlight in and a lit room's warm light out at night |
| Window light strength | `windowLightStrength` | float | 0.5 | 0 to 1 | How strong the glow round the sun's patches is |
| Window light softness | `windowLightSoftness` | float | 0.5 | 0 to 1 | Tight round each patch to wide and soft (0.15 to 1.5 m along the window's plane) |
| Window light reach | `windowLightReach` | float | 3 | 0.5 to 8 m | How far the night light spreads from the glass |
| Night glow outside | `nightGlowOut` | float | 0.5 | 0 to 1 | A lit room's warm light on the ground and walls outside at night; 0 turns it off |
| Moonlight inside | `moonlightIn` | float | 0.5 | 0 to 1 | Cool light through the windows at night; 0 turns it off |

## Compatibility and interactions

- Shares the story grids and light blockers of [Night Lighting](night-lighting/README.md); acts by day only.
- Runs in the post-scene chain with [Ambient Occlusion](ambient-occlusion.md) and [Depth Blur](depth-blur.md); its order
  relative to them is not decided.

## Limitations

- No furniture or Sims test yet, and the game's own window glow stays under the patch.
- The wall test uses the occluder lot's walls, roofs and floors only; ground outside the lot's mesh is always in the sun.
- Window bars come from each window's own mesh once the game has drawn it (see Window bars below). A window not drawn yet since the lot loaded, a glass door (not read yet) and a window whose mesh is not recognised get a plain patch.
- Round windows (type 8) and skylights are not drawn from panes; a lot with only those uses the wall openings.
- Up to 40 openings are drawn (the shader must stay under the ps_3_0 constant limit); the nearest are not preferred, so a lot with more shows the first 40 read.

## Technical reference

Post-scene effect `PostScene::kSunRays` (15, after Ambient Occlusion); one ps_3_0 shader through `ShaderCache`, blend
`dst x patch + dst`, then the same patch added once more at 12 % so a dark floor shows it too; `RtOutdoorLamps::ProxyLot` gives the lot. The sun direction is the one the game's scene shaders light with (pixel c1 of the passes that set c0 as the sun colour, kept only with a bearing within about 6 degrees of the sky's); the sky object's field (`sky+0x6B0`, sign made upward) gives the bearing and is the fallback. On one test lot at one moment the sky field read 16 degrees of height and the shaders 46 degrees at the same bearing, which moved every patch too far from its window. Unverified and to be captured before code depends on them: the light colour (`sky+0x800`); that a type 7 window light's rectangle is the glass and not a larger daylight patch; the shader pair of the game's window glow draw; whether the window glass texture's alpha carries the pane
layout; whether the glow can be scaled at the window light objects; the cost of drawing casters on a large lot.

## Furniture, Sims, glass doors and blinds

Ported from the TS3Rays mod; all of it is unverified in game on Apex.

- **Furniture and Sims shadows.** `features/object_shadows.h` draws the scene's objects a second time into a 2048 x 2048 depth map seen from the sun (a box 20 m wide and 40 m deep around the point the camera looks at). The vertex shaders it takes are the ones TS3Rays listed; the draw's clip matrix is replaced by one that maps the object into the map. The window glass is left out. The patch shader compares each point's depth in that map with a 3 x 3 soft edge. The map is made from the same frame's draws and used by the pass in that frame.
- **Sims.** The same draws of the three skinned vertex shaders go into a screen-sized mask, tested against the scene's depth. The shader lights a Sim with a flat share of the sun and does not shade a Sim by its own body.
- **Glass doors.** A draw of the door vertex shader with the glass pixel shader gives a plain patch from the door's box (thin, 1.5 to 3.2 m tall, at least 0.5 m wide, starting near the floor). The door's world position comes from its clip matrix and the camera's inverse.
- **Blinds.** The 230-triangle blind mesh of the window shader is read as a flat piece; the part of a window's picture it covers is closed, so a blind stops the patch where it hangs.
- **Roofs and overhangs.** Also from the game's own sun shadow map, see above.

The log says what was found: `[ObjectShadows]` lines, `[WindowBars] a draw of the window vertex shader with pixel shader id` and `a glass door read` / `a blind read`.

## Light shafts

A separate full-screen pass (its own pixel shader, so a compile failure leaves the patches alone) draws the beam between each window and its patch. Per pixel it rebuilds the view ray from the depth, clips it against each opening's beam analytically, takes twelve jittered samples with the window's bars picture, and adds a glow scaled by the ray's length inside the beam and a forward-scattering phase. It uses the same blocking as the patches: the game's roof shadow map at the window, and the wall and roof map along the beam. One quad per opening covers the beam's screen box. A beam stops 1.1 m under its opening's bottom edge (the storey's floor, at most), so an upstairs window's shaft cannot show in the room below. The glow is added (one, one), so it never darkens. Unverified in game.

## Window light

By day it is a glow round the sun's patches, worked out in the patch pass itself: per opening, a rounded outline round the whole opening (in the window's plane, 0.15 to 1.5 m wide by the softness setting, steep next to the patch with a long soft tail) is added to the patch's brightness at a share, weaker inside the opening so the bars stay readable. The roof's shadow only dims it (to 40 %, as skylight still comes through the window); furniture and the wall map block it as they do the patch. Only surfaces on the room side of the opening get it. Nothing is drawn round the glass by day.

At night a separate full-screen pass (its own shader) adds, per opening, a soft light round the glass: its distance to the opening's rectangle gives a bloom close to the glass and a fill that fades out to the reach. Which side is the room comes from the lot's roofed tiles (a point 0.6 m to one side under a roof, the other not); where the lot does not say, both sides get half. The shape is cool blue on the room side (moonlight) and warm on the outside (the lit room's light out), each with its own strength, and starts only when the sun's patches are nearly gone (the last quarter of their fade). It does not test walls between rooms (the reach limits it) and every window glows at night, lit room or not. Unverified in game.

## Morning fade

The night level flips off within seconds, so the patches come in over the same game hours as the evening ramp: the rise of the fade is limited per game hour, and a load or a jump of the clock takes the value as it is.

## Window bars

`features/window_bars.h` hooks the draws of the window vertex shader (id c3f2eb1c, the id a standalone window mod found on Steam
1.67.2; unverified here, so the log says when it is seen). A draw into the scene (not the square shadow map, not a small
preview target) gives the model-to-world matrix (vertex constants c12 to c14). The mesh is read once: its vertices are four
16-bit integers (x y z w, position xyz / w) and `features/window_mask.h` rasterises its triangles seen from the front into a
64 x 128 picture, finds the glass area (the columns and rows mostly open) and resamples the bars over it. The window's glass
rectangle in the world is the box mapped through the matrix, cropped to the glass area. `SunRaysPatch` puts these windows
first among the rows and drops the lot rows they cover; every other lot row stays as a plain patch. Each row's picture is a
slot of one 512 x 640 texture the shader samples. The ids, the size limits (a window is a thin plate with its sill 0.3 to 1.6
m up) and the open-share limits are the standalone mod's and are unverified here.
Not done: glass doors (skinned, their matrix is in c188 to c191), a flipped model (the picture assumes the model's width axis
runs the same way as the glass row's), blinds (their mesh has 230 triangles and is skipped).

## Rejected approaches

- A port of the standalone mod's mid-frame draw injection and private depth replay: Apex has the shared depth, camera
  and post-scene chain, and the story grids give the openings exactly.

## See also

- [Validation](../validation/sun-rays.md)
