# 82_circuit

A world in sectors with baked visibility ([k64/world.h](../../docs/WORLD.md)), big textures cut
into tiles at full resolution (`+split`, a 512x512 ground map) and a menu with a HUD
([k64/ui.h](../../docs/UI.md)). Every asset comes from `make_world.py`: an original three-lobed
road around a central massif, hills, brick walls and kerbs.

The camera drives itself. The menu closes after two seconds if nobody touches the pad.
START shows or hides it; the D-pad or stick edit it.

Self-test at start-up: at 24 points of the lap, the frame drawn with the visibility table must
match the frame drawn with frustum culling only, while drawing fewer sectors.
