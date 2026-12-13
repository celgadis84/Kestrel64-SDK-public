# 103 — Third person shooter

third person shooter (showcase): a town square at dusk ringed by plastered and brick houses with tiled gable roofs, a church with a bell tower, a fountain spraying water, a market with striped awnings, plane trees, parked cars, lamps and cover (barriers, sandbags, crates, explosive barrels). The player is a skinned soldier in navy (same rig as demo 102's enemies, own colours, seven clips cross-faded) followed by the over-the-shoulder camera of k64/cam/tps.h, pulled in by the collision mesh so walls never hide him; aiming (R) zooms over the shoulder and turns him to the crosshair. Shots are traced twice: from the camera through the crosshair to find the aim point, then from the rifle's muzzle to it (corners block). Six enemy soldiers patrol, see, chase, shoot and die. Same kits as demo 102: k64/geo.h chunks drawn behind a frustum test, k64/col/mesh.h, sky with time of day and weather, glows (muzzle flashes, sparks, spray, lit windows and lamps at night), decals, RSP-mixed sound.

Controls: stick move (camera relative; full tilt runs), C buttons orbit the camera, R aim, Z fire, A jump, B reload, D-pad left / right time of day, D-pad up weather, START autopilot (on at boot).

Self-test (CPU): the collision mesh is built, the church steps climb, a house front stops the player, ground and wall rays, a house blocks the line of sight and the square does not, the camera is pulled in by a wall, hit spheres, soldier and hero clips, gun sound; on the first frame the hero is on screen and the square is drawn.

## Build and run

`ninja -C build` builds `build/demos/103_tps/103_tps.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
