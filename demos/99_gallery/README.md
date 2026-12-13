# 99 — Technique gallery

A night courtyard where the SDK's advanced techniques are shown together, one labelled camera
station each. It is the living showcase: every new advanced technique is added here as a new
station.

Stations (the camera glides between them every 9 s):

1. **Planar mirror floor** (`k64/fx/mirror.h`): the courtyard is drawn a second time from the
   camera mirrored in the floor into a 160x120 image, laid on the polished stone as a Fresnel
   layer, z-tested so the objects hide their own reflection.
2. **RSP point lights** (`K64_KGFX_POINTLIGHTS`): two flickering braziers and two wandering
   wisps light the floor, walls, columns and statue per vertex in a kgfx overlay, on top of a
   dim moonlight.
3. **Projected shadow** (`k64/shadow.h`): the statue is drawn flat from the slowly turning moon
   into a 44x44 RGBA16 map (one TMEM load); the floor samples it bilinear and multiplies it
   into its lighting, so the statue's shadow wheels round the pedestal.
4. **Emboss brick walls** (`k64/rdpmode.h`): a procedural 64x64 I8 brick height map, 2-cycle
   RDP emboss on top of the vertex lighting; each wall's bump offset and gain follow the
   nearest wisp.
5. **Toon + wind** (`k64/fx/toon.h`, `k64/fx/wind.h`): the statue's ball cel-shaded by texgen
   with an ink hull; two banners ripple and a ring of 120 grass blades bends in the gusts,
   wind lines drift across the courtyard.
6. **Heat haze** (`k64/fx/distort.h`): after the frame is drawn, the air over both flames is
   re-sampled by the RDP in 16x4 cells with wavy offsets, strongest mid-column.
7. **Courtyard + post FX** (showcase layer): bloom on the flames and vignette at boot; colour
   grade and motion blur from the L menu.

The shadow, emboss walls, wind props and heat haze stay on at every station; the toon ball
replaces the lit one only at its station.

Controls: D-pad left / right picks a station, A toggles the auto tour, L opens the graphics
options (telemetry is off by default).

Frame-0 self-test (log): kgfx status of the shadow, mirror and main passes, a non-empty
mirror layer and shadowed texels in the map.

Performance in kestrel64 (`KESTREL_CACHECOST=1`): ~19 FPS with all stations' effects and
bloom + vignette; CPU ~17 ms (shadow pass, wind, haze), RSP ~8 ms.

## Build and run

`ninja -C build` builds `build/demos/99_gallery/99_gallery.z64`; it runs on hardware
(flashcart) and in emulators.
