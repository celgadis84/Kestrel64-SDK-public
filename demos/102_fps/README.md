# 102 — First person shooter

first person shooter (showcase): a fenced industrial yard with a warehouse (catwalk, stairs, trusses), shipping containers, crates, an office, street lamps and explosive barrels, patrolled by six skinned soldiers (k64/model.h: multi-material blob, seven clips, cross-faded) that see, chase, shoot and die. Everything comes from the SDK kits: the map is built with k64/geo.h into chunks drawn material by material behind a frustum test (k64/frustum.h), the player walks the same boxes as a collision mesh (k64/col/mesh.h) with the FPS camera (k64/cam/fps.h: head bob, stair smoothing), sky with time of day and weather (k64/fx/sky.h, weather.h), muzzle flashes, sparks, smoke, tracers and lamp halos as glows (k64/fx/glow.h), bullet decals, and gun / footstep / explosion / wind / rain sound mixed on the RSP (k64/audio.h). The weapon is drawn last over a cleared depth band with its own near plane, so it never clips into walls.

Multiplayer (k64/split.h): up to four local players in split-screen (2P top/bottom or left/right; 3P on a 2x2 grid with a free panel showing the map or the scores, or with one player on half the screen; 4P), each with a soldier body the others see. Modes: solo patrol, deathmatch (players and soldier bots, everyone against everyone, first to 10 frags) and horde (the players together against waves of soldiers, each wave bigger and tougher; the fallen come back when a wave is cleared). A missing or idle pad plays itself (autopilot).

Controls: stick forward / back and turn, C left / right strafe, C up / down look, Z fire, R aim down the sights, A jump, B reload, D-pad left / right time of day, D-pad up weather, START game setup (mode, players, split layout, bots, panel, autopilot), L graphics options.

Self-test (CPU): the collision mesh is built, the stairs climb to the catwalk, the south wall stops the player, ground and wall rays, a warehouse wall blocks the line of sight, head and body hit spheres, the soldier clips and scale, gun sound; on the first frame the hands are on screen and the yard is drawn.

## Build and run

`ninja -C build` builds `build/demos/102_fps/102_fps.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
