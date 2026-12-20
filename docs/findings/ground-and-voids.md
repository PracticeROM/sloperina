# The ground map, void-outs and where a load puts Link

The void check and the restart point both depend on a voxel map of the walkable ground, not on the collision. This file
covers that map and its probes, what triggers a void-out, the restart point a save records and the search a load
runs round it, and the safety sections that turn saving and warping off.

## Where Link voids out: the ground map, its two probes and the void areas

*V131072; from the disassembly, the view checked in game 14th November 2026.*

Link can void on ground that looks solid and walk on thin air without voiding, because the void check doesn't use
the collision. It uses a voxel map of the walkable ground. Checked in game: the deadly cells, the 8 unit rule and
the flags they set (the view and its log agree with where Link voids). From the disassembly and the files only:
the probes' workings, what switches the flags off, and the void areas' shapes.

- **The ground map** (VolumeStats, `Phive/VolumeStats/<Area>/*.bpvsts.zs`): its manager is
  `[[[[main+0x4C7DF00]]+0xC0]+0x170]`. `+0x10` heads a linked list of the loaded areas (`+0x18` the first node,
  `+0x24` an i32: where the node is in an area; a node's `+0x08` the next). An area's holder `[area+0x90]` has
  `+0x28` a count and `+0x30` pointers to its chunks. A map has many loaded at once (96 to 144 seen), most of them
  far from Link.
- **A chunk** is 256^3 one-unit cells as a sparse octree of 8 levels: its origin (3 x i32, cells) at `+0x00`,
  the levels' node arrays at `+0x168 + level * 8`. A node is a u32: bits 0-7 which of its 8 children exist (bit
  `x | y << 1 | z << 2`), bits 8-31 the index of its first child in the next level's array; the children there are
  come one after another, so child c's index is that plus the count of set bits below c. Chunks overlap: one only
  answers for its cells 3..253. A cell that's set is walkable space just over the ground.
- **The cells' records:** each level has a bit stream at `chunk+0x28 + level * 0x28`: `+0x10` the data, `+0x18` the
  bits a record, `+0x1C` its format; record n of level L belongs to node n of level L + 1 (level 7's to the cells).
  The 7 formats are a table at `main+0x3EE8840`, 0x74 bytes each: `+0x04 + f` a byte, 1 if the format has field f,
  `+0x1C + f * 4` the field's first bit (a format past the table reads as format 0). A field is read from the
  deepest level whose format has it, bits lowest first. Only format 6 has fields 20 (1 bit) and 21 (4 bits, times
  2/3); in the files the overworld's chunks use it and the dungeons' don't, so a dungeon's cells should never be deadly
  (not checked in game).
- **The probes** are in Link's probe object `[[actor+0x270]+0x460]`, run once a frame (`main+0x388340`; `main+0x38AEF0` fills
  it from cells round Link's position rounded to 1 m):
  - probe A casts straight down from a little over Link (5000 units long, so from any height), from Link's middle and
    in turn from 8 points 0.6 units round it: hit `+0x37C` bit 0, where it landed `+0x360`, its distance `+0x510`;
  - probe C looks for the nearest set cell with 64 rays all round (only 7 of them a frame once it has one) and
    keeps the best it has found until a nearer one turns up: hit `+0xBBC` bit 0, the cell `+0xBA0`, its distance
    `+0x1158`, and that distance level (x and z only) `+0x115C`. The old point is never checked again, so off the
    map it's as good as frozen;
    - **How probe C updates (`main+0x38AEF0`, 1.0.0 `main+0x4D8810`):** starts from the probe's query position
      `Q = probe+0xE0` (when probe A hit, first casts from probe A's hit cell centre toward `Q`, snapping `Q` to
      any intervening hit cell centre). Computes the current **3D** distance `|Q - C|` (not 2D horizontal) to
      probe C's remembered point `C = probe+0xBA0`. Across a 10-frame phase counter (`probe+0x1160` = 0..9,
      stride 10, 6–7 rays/frame; all 64 when `+0xBBC` bit 0 is clear), fires 64 Fibonacci-sphere rays
      `y = 1 - (2i+1)/64`, `r = sin(acos(y))`, `theta = i * 3.8832221` (`2*pi/phi`), up to `L_max = [[probe+0xA0]+0x150]+0x44`
      (`5000.0` if `< 0`). The octree DDA (`main+0x543240`) with filter `main+0x3209720` hits only when a ray
      **exits** a mapped leaf cell (level 7) across face `d` (`0:-X, 1:+X, 2:-Y, 3:+Y, 4:-Z, 5:+Z`) whose
      6-bit `Intersect` (field 0) or `IntersectWater` (field 19) bit `1 << d` is set. Probe C replaces `C` if
      and only if a ray hits at a **strictly smaller 3D distance** than `|Q - C|`.
    - **Its stored hit:** probe C stores its `VolumeStatsHit` at sensor (the probe object) `+0x948..+0xD4F` (vtable `+0x948`, 8 level records `+0x950..+0xB8F`, `max_level` `+0xB90`, `chunk_origin` `+0xB94`, anchor `point` `+0xBA0`, `cell` `+0xBAC`, `hit_face` `+0xBB8`, `has_point` `+0xBBC` bit 0, `extra_flags` `+0xBC0`, `extra_count` `+0xD48`) plus `dist3` `+0x1158`, `dist2` `+0x115C`, and the 10-frame Fibonacci ray rotation counter `ray_phase` `+0x1160` (0..9; identical offsets in 1.0.0 and 1.1.1). When `has_point == 0`, `main+0x38AEF0` (`0x38B554`) resets `ray_phase` to 0 and runs all 64 Fibonacci-sphere rays in a single frame; when `has_point != 0`, it shoots 6–7 rays/frame (stride 10) and only shifts `point` if a ray hits strictly closer in 3D than `|Q - C|`. Every `VolumeStatsHit` reader (`0x388340`, `0x38AEF0`, `0x38E3DC0`, `0x541A20`) skips level/extra record pointers when `max_level < 0` and `extra_count < 0`, so `features/saves/memfile.cpp` safely saves/restores Probe C's anchor/cell/phase (zeroing records and setting both counts to `-1`, and appending under `kExtraVoidRing` in `.szm` `XTRA`), and clears Probe C (`has_point = 0`) while teleporting or loading older `.szm` files without ring data to force a fresh 64-ray scan.
    - **Phive collision raycast for ground shading:** `main+0x5FF750` (1.0.0 `main+0x582D00`, unique 48-word
      signature match) casts `(from, to, &hit, ignore, layer=0x1A, 0)` using a `0x180`-byte stack `RayCastHit`
      with vtables `main+0x497FBA0` / `main+0x4C31470` (1.0.0 `main+0x491B278` / `main+0x4BCB868`), returning
      hit pos at `+0x24` and normal at `+0x30`. features/views/voidmap.cpp samples ground heights on a world-snapped disk
      around Link (radius 11 cells, incrementally shifted as Link walks) and evaluates probe C's 64-ray check
      on each cell to shade ground green (fence moves) or red (fence stays stuck).
  - `+0xA8` bit 18: Link is more than 5 units outside the probe's own box, `+0xEC..+0x100` (the VolumeStats AABB, by its
    shape); `main+0x38AEF0` sets it.
- **The flags:** `main+0x5F90A0` clears and rebuilds Link's ground flags P`+0x13D0` every frame
  (P = `[[actor+0x270]+0x358]`):
  - bit 11: outside |x| ≤ 5000, -3000 ≤ y ≤ 5000, |z| ≤ 4000.
  - bit 24 (0x1000000, `main+0x5FA87C`): **off valid ground**. Probe A missed, whatever probe C does (a miss included), or probe A's hit is
    5 units or more under Link (or has no distance; not while P`+0x13D0` bit 18 is set; probe C isn't read then).
    Never voids by itself: it only stops the restart point following Link ([Where a load puts Link](#where-a-load-puts-link-the-restart-point-savepos-and-the-safe-place-search)).
    On map floor both probes hit close by. On out-of-bounds floor only probe C hits, so the point stops following
    Link there. Out-of-bounds floor near valid ground (within 5 m) is expected to keep it following (not tested).
  - bit 25 (0x2000000): probe A missed **and** probe C's cell is 8.0 units or more away level. Voids.
  - bit 19 (0x80000): the cell probe A landed on has field 20 set and field 21 over 3.0, or, at once, probe `+0xA8`
    bit 18. Voids.
  - bit 20 (`main+0x5FB84C`), the same step's next part, after bit 24 is settled: the cell's attribute 8
    (`[S+0x108]` vfunc `+0xB0`, arg 8, returns value and valid bytes) is set, whatever its value, or it isn't and
    its value (vfunc `+0xB8`, a float, only read when probe A hit) is 1 or less. It holds the restart point too;
    seen holding it out of bounds as young Link, where bit 24 wasn't set.
  - The flag builder gives bit 19 by the same reads: attribute 8 set and its value over 3. That is the rule of
    record fields 20 and 21 above, so the two are taken to be those fields, which by their place in the attribute
    list ([Void-outs](#void-outs-abyss-what-triggers-one)) are `OutsideOuterBoundary` and `OuterBoundaryDist`. The
    call's argument 8 hasn't been traced to the field.

  Bits 24, 25, 19 and 20 aren't set while the probe hasn't run since its reset (`+0xA8` bit 1 clear), while
  `[[main+0x4E94840]+0x68]` ≠ 0 (the event manager's `+0x68`, [Ending the running event](events-and-quests.md#ending-the-running-event): an event running: talking, a chest, a cutscene, a loading zone) or while P`+0x1C54`
  bit 0 (the frame after an event). `main+0x82C510` turns them into the void (its type at P`+0x191C`); it only runs
  with Link's own update, so nothing voids while the game is paused (the ocarina, the menus).
- **The void areas** are placed `Area` actors that a layout's `AiGroups` tie to a logic module
  `Gimmick_AreaContact_FallDown`, `..._FallDownMountian` or `..._FallDown_GanonCastle` (their node
  `HoldSensorHitInfoGiveAbyssActor`, `main+0x31E4614`, sends a death request, reason FallIntoAbyss, to what its
  sensor holds; `..._FallDown_Item` is for dropped items and isn't one). 131 in 39 maps. 73 of them are thin
  discs (a cylinder of scale 1, 0.1, 1) at the holes down into grottos, which start with the same fall; 58 are
  boxes, the real void volumes (Ganon's Castle has one 800 units across under everything). An Area has no shape in
  its pack: `main+0x334FD40` makes it from the placement, reading the blackboard's `RigidBodyShapeType` (1 when
  it isn't given: a box; 3: a cylinder; 0: a sphere). Its origin is the middle of its bottom: the shape's centre is
  Scale.y up the actor's own Y axis, a box's half extents are Scale, a cylinder's radius Scale.x and height
  2 Scale.y. Not checked in game: the exact placement of each shape, and whether every one is on all the time.
- **Not from either:** floors whose material is tagged Abyss void on touch (P`+0x13E8` bit 4, read from the
  ground under Link within about 2 units), and crushers and the like send the same death request. The tag
  (user shape tag 4; presets `Floor_Abyss`, `Material_Sand_Abyss`, `Material_Metal_Spike_Abyss`) is on 84
  triangles of the whole game's static collision and on no actor's mesh but one room's: a flat floor at
  y -39.4 under the Shadow Temple's chasm (10 triangles), and two spike blocks there, which hurt instead
  (a Spike sub-material cancels the tag). So it isn't drawn.
- **The view** (features/views/voidmap.cpp, features/views/airwall.cpp): the cells round Link (48 x 64 x 48, 48 of the 64 under Link) are read out
  of the chunks that reach that box every 120 frames or when Link has moved 4 cells; the outlines are made Link's
  layer first, then outward, so that what's left out when there are too many is far away. About 3 ms a read on
  Lichii in the busiest place found (Kokiri Forest's hillsides, more deadly cells than fit).
  - **A first version missed cells next to Link** twice: it filled its lines from the box's bottom layer up, so
    the room ran out before Link's layer in a place with many deadly cells; and it stopped at the list's first 64
    chunks, with the ones round Link later in it. A log line saying what the view held where Link voided told
    the two apart.
  - **Faces in the world on the game's UI shader:** its `view` uniform is a full 4x4, so a second one with a
    perspective matrix (x and y by the half fov's tangents, w the distance ahead, z scaled so z / w is the game's
    depth) draws a quad whose element matrix puts it in the world (`gpu::push_world_face`), and the scene's
    depth hides it. Worked as written.
- **1.0.0** (22nd November 2026, from a memory dump): the ground map's slot is `main+0x4C18258` (v131072's 40 loads
  of `0x4C7DF00` map to it) and the record formats `main+0x3E89420` (the same 7 x 0x74 bytes). In game its manager
  (`+0xC0`, `+0x170`) held a loaded area with 18 chunks. Not yet checked in game with the view on.

## Void-outs ("Abyss"): what triggers one

*V131072; from the disassembly and game files; the grid's 8 m rule checked in game.*

The game calls a void-out an *abyss*. The player gets reaction `PreAbyss` (reaction type 1 of `None, PreAbyss,
PreEvent, Guard, ...`), whose AI (`Player.scheduler.reactionpreabyss` / `Player.action.reactionpreabyss` in the
Player packs) runs `ExecutePlayerReactionPreAbyss` and the event `DmF_SY_FallDown` (fade, `EventPlayerAbyss`,
`EventPlayerPostAbyss`, Navi's hint, `EventTriggerPlayerSetInvincibleAfterReturnAbyss`). The event branches on the
**abyss type** P`+0x191C` (P = Link's player component, [Where a load puts Link](#where-a-load-puts-link-the-restart-point-savepos-and-the-safe-place-search)) with `EventQueryCheckPlayerAbyssType`.

- **The decision** is `main+0x82C510(P)` (called from `main+0x82BBB0` and `main+0x27D4DD0`). It writes the type to
  P`+0x191C` and to a global (`[[main+0x4C7FC80]]+0x2B30`, flag `+0x2B34` = 1). It's the only store of a non-zero
  type; the other stores (`main+0xE5837C`, `0x11A73E0`, `0x26B0B0C`, `0x27935D4`) clear it. It fires when any of:
  - **contact** (type 3): the decision takes the strongest abyss value among the sensor bodies Link touches (the
    list at `L+0x40` with L = `[[[[[actor+0x270]+0x1B0]+0x18]+0x270]+0x198]`; each body: flags `+0x268` bit 2,
    `+0x44 & 0x14` clear, byte `+0x35` bit 7 clear, value `+0x68` when `+0x6C` = 1, else 0) and `main+0x82C710`
    compares it with a threshold param `+0x110`: contact when the value is at least the threshold, or, with a
    threshold ≤ 0, when it's above 0.
    These are the placed `Gimmick_AreaContact_FallDown*` / `*_FallDownMountian` / `*_FallDown_GanonCastle` logic
    areas and similar prefabs (Water Temple whirlpool, Shadow/Spirit/Ganon's Castle rooms, StalfosStage), whose
    graphs use `HoldSensorHitInfoGiveAbyssActor[Condition]`;
  - **ground flags** P`+0x13D0` **bit 25 or bit 19** (`ldrh [P+0x13D2]; tst #0x208`), both from the VolumeStats
    grid below;
  - P`+0x13E8` bit 4, with exceptions by P`+0x13D0` bit 7:
    - bit 7 clear: unless P`+0x13FB` bit 2;
    - bit 7 set and P`+0x7E8` = 2: never;
    - bit 7 set otherwise: always, and with P`+0x13D0` bit 8 and P`+0x1C30` bit 6 also when the height P`+0x16A0` is
      above the float `*main+0xE13F70()` (or NaN) (not looked at further);
  - P`+0x28` bit 2.

  Without contact the type is 7 (P`+0x13D0` bit 7), 4/5/8/9 (P`+0x28` bits 3/4/5/6), else **1**.
  It returns nothing; both callers read P`+0x191C` right after it and start the void-out when it isn't 0
  (`main+0x27D4DD0` picks the reaction by type). 1.0.0 (v65536): `main+0x818640`, the same code but for branch
  targets and its global (`+0x1DA8` / `+0x1DAC`); its callers are `main+0x817CE0` and `main+0x2783230`.
- **The mod's link > no void outs** patches its first instruction (`pacibsp`) to a cave stub that returns at
  once while bit 4 of the lock slot is set, so no type is ever stored (`host/mkips.cpp`, `features/link/lock.cpp`).
- **The grid is VolumeStats** (PhiveConfig `VolumeStats*`): a baked sparse voxel octree per map in
  `romfs/Phive/VolumeStats/<Map>/<Map>[_Xn_Zn][_presence_<state>].bpvsts.zs` (1065 files; field maps are tiled like
  the static compounds; structures `Default1m`, `Dungeon1m`, `Field1m`, `Field4m`, ...). Attributes: `Intersect,
  Material, WaterDepth_, WaterDist, WaterArea_, InWater, IsWaterSurface, WaterMat_, WaterFlow_, DungeonRoomId,
  InDoor, OnGroundRoomArea, InHidingHole, HoleIndex, GlobalWindFlow, GlobalWaterFlow, IntersectForAir,
  SixDirMaterials, buffer, IntersectWater, OutsideOuterBoundary, OuterBoundaryDist`. Its box per scene is in
  `romfs/Game/VolumeStatsAABB/`. **Several maps have one grid per game state**, chosen by flags: `_presence_` files
  for the Water Temple's water levels, Lake Hylia (`LakeHrl`, `IceDel`, `Dm_Awake_Water`), Forest Temple
  (`Left`/`Right` corridors), Spirit Temple `Lift`, Gerudo Training Ground `Room04`, Dodongo's Cavern `Clear22`,
  Bottom of the Well `Blow_Ocarina`, the Royal Family's Tomb `RFTomb_Open`, Zora's Domain/River water.
  The loaded chunks' layout is in [Where Link voids out](#where-link-voids-out-the-ground-map-its-two-probes-and-the-void-areas).
- **The probes and the ground flags** they set are in [Where Link voids out](#where-link-voids-out-the-ground-map-its-two-probes-and-the-void-areas): bit 25 (probe A
  missed and probe C's cell is 8 m or more away) and bit 19 (the boundary fields, or Link outside the grid's box)
  void.
- **Checked in game** (Sacred Forest Meadow, child; a temporary void-out log, not in the repo, ~50 positions round
  (-31..-28, 122..131, -121..-115), a ledge west of the grid's box, x min -29):
  - Probe C's distance is **how far the nearest valid grid ground is, not floor below Link.** Link stood on solid
    ground at y 131.16 with 8.16 and fell 7 m down a slope with it going 7.78 → 8.74. It changes smoothly
    with position (by up to 1.7 m over 0.6 m sideways), so it looks like an interpolated distance field.
  - Probe A missed (bit 24) everywhere there. **Every void-out had probe C at 8.06–8.87; every position under 8
    (7.06–7.98) held**, and that included standing for seconds at 7.85. Nothing else differed. Bit 25 comes on
    one frame after the distance passes 8, and the void-out comes the frame after that.
  - Teleporting there didn't void at random either: the same rule held.
  - One void-out came from bit 19 with probe A hitting (levitating up at (-21.9, 120.8, -114.7)), the boundary
    attribute case above.
- **Why void-outs can seem random:**
  - mostly, **the 8 m contour runs through places Link can stand**, so a few tenths of a metre in where he lands
    or stops decides it, and in-game nothing marks where it is (seen above);
  - field maps load their grid tile by tile, and dungeons swap whole grids with game state (above);
  - the check doesn't run during events, so ending one (the ocarina, a text box) can let it fire later;
  - the contact areas are logic graphs with their own conditions (`...Condition` nodes), not plain volumes.
- **Not the trigger:** `Obj_Abyss_A_01` (placed in many dungeons) is only a dark bottom model with a dummy physics
  param.
- The collision's user shape tag `Abyss` (bit 4, mask 0x10) is a trigger: a floor tagged with it voids on touch,
  through P`+0x13E8` bit 4 in the decision above ([Where Link voids out](#where-link-voids-out-the-ground-map-its-two-probes-and-the-void-areas), "Not from either").
- Where a void-out puts Link back (`EventPlayerPostAbyss`, `main+0x26BA6F0`'s node) wasn't followed.

## Where a load puts Link: the restart point, SavePos and the safe-place search

*V131072; checked in game.*

After a save and load Link sometimes appears somewhere other than where he saved, sometimes past a wall. Two
things cause it: the save records a *restart point*, not Link's position, and the load runs a search around that
point.

- **The restart point** (P = Link's player component `[[actor+0x270]+0x358]`) is updated every frame by
  `main+0x60A41C`. It's skipped (the point stays where it was) when any of these hold:
  - state id (`[[[actor+0x270]+0x188]+0x1C0]+0x28`, or `+0x4C` when that is `0x11A`) is `0x22`, `0x23`, `0x24`, `0x56`
    or `0xFF` (unless P`+0xE5D` bit 2), or `0x9C`;
  - P`+0x21` bit 1, `[[main+0x4E94840]+0x68]` ≠ 0 (probably an event running), `+0xB8` bit 14, P`+0x13D0` bit 9;
  - not grounded (P`+0x13D0` bit 2) and not standing on a body;
  - on a body: P`+0x1C34 & 0xC8`, P`+0x13D0 & 0x1182800`, P`+0x2C` bit 19, or the P`+0x15D4` timer > 0;
  - hard-coded boxes in WaterTemple and CrumblingGanonCastle;
  - deep water (water info `+0x78` depth, `+0x38` surface y, compared with Link's y).
  - P`+0x13D0 & 0x1182800` (with P`+0x1C34 & 0xC8` and P`+0x2C` bit 19). P`+0x13D0` is Link's ground flags,
    described in [The flags](#where-link-voids-out-the-ground-map-its-two-probes-and-the-void-areas): its bits 11, 24 and 20 hold the point.
    - **Putting the ocarina away** is an event. In the frame it ends, the flags are rebuilt while it's still running
      (no bit 24) and the update runs after it has ended, so the point jumps to Link once. The mod only shows where
      bit 24 or 20 holds the point (`features/views/savepos.cpp`, a dark green mark); it doesn't move the point. Clearing the bit from the
      mod's frame does nothing: the mod runs outside the window between the rebuild and the update.

  On map collision the point becomes the actor's position (`actor+0x31C`), stored at P`+0x18A4` with yaw P`+0x18C4`,
  and P`+0x18B0` = 1 (ready; P`+0x30` bit 11 is set too). On a body (a moving block, a platform) `main+0x2E7FE80`
  decides; a refusal sets the cooldown P`+0x18CC` = 35, which counts down and blocks the hand-off below; unsafe
  frames set it to 1. P`+0x1948` not NaN: an area sensor forces the point (P`+0x1950..0x1974`). A second copy at
  P`+0x18B4`/`+0x18C8` is used while P`+0x1C34` bit 4. The point is also read by `main+0x2814620`, the enter
  of the AI node `ExecutePlayerUseWarpItem` (Farore's Wind), and by `main+0x30170E0`.
- **The hand-off** at `main+0x60830C` (inside `main+0x6080C0`, which also writes `PlayerStatus.CurrentPos` /
  `CurrentDir` every frame) copies it to AutoSaveMgr (scene component 12, [The scene's managers](maps-and-warps.md#the-scenes-managers)) slot B: yaw `+0x178`, position
  `+0x17C`, valid `+0x188` = 1, `+0x189`, `+0x18A`. Slot A (`+0x198` yaw, `+0x19C` position, valid `+0x1A8`) comes from
  elsewhere and wins when valid.
- **SavePos:** every frame AutoSaveMgr's update (`main+0x32762B0`) writes the chosen slot to `PlayerStatus.SavePos`
  (member `0x796246EA`) and `SavePosRadY` (member `0x3BE1E51E`, MurmurHash3 of that name) and sets bool
  `0x945046CE`. A save stores both CurrentPos and SavePos. SavePos always equals the restart point and CurrentPos
  Link's position; saving from the same spot reloads at the same place every time (it isn't a timing effect).
- **The load:** `TitleToMainWithLoadSave` places Link at SavePos / SavePosRadY, then `SceneBeginning.module.ainb`
  runs `SeqQueryPlayerSearchSafetyPlace` (input Position, IsRiding) and `SeqOneShotSetPlayerPos` with its result
  (`IsWaitBeforePlayerSafetyPos` waits for it).
- **The query node** (name `0x3302290`, vtable slot `0x4BCF368`, binder `0xD87BA0`), calc `main+0x945220`:
  - the player: `main+0x945110` (node → scene) → `main+0x945170` (scene component `[S+0x58]+0x78`, ResidentActorMgr,
    component 15) → `main+0x37CCA0` → `main+0x375BA0(&handle, 0, 1)`, a counted handle with the actor at `+8`,
    released by `main+0x947300(handle+0x20)` when its byte `+0x10` is 1. Probably the actor `link_actor()` returns
    (not checked);
  - Position is `[node+0x20] & ~3`, the output `[node+0x30] & ~3`, IsRiding `[[node+0x28]]`; if riding,
    `main+0x30256C0(player, &info)` fills an 8-byte info `{u32, u8}`, passed only when its u32 isn't 0;
  - `found = main+0x945310(player, &pos, &out, riding_info_or_NULL, 0, 0)`, stored at `node+0x38`.
- **`main+0x945310`** (the search):
  - `main+0xA47390(&flag, &a, &b, player, &pos, riding)` checks the spot, with extents = an empty box copied from
    `[main+0x4C7F978]` (FLT_MAX / -FLT_MAX). What it checks isn't known. It sets `fallback` (below): 1 when flag = 1
    and (`a` = 0 or `b` ≠ 4), else 0.
  - Riding, or the check failed: `main+0xA46090` searches sideways. If it finds a place the result is (x, saved y, z)
    and the search stops.
  - Otherwise (or if that failed) `main+0x3024A20` runs the ring search. If it finds nothing, out = the input and
    found = 0.
- **The ring search** `main+0x3024A20(out, player, &pos, fallback, extents, riding, info, flag)`. Candidate offsets
  (x, y, z) from the saved point, in the order tested:

  | ring | radius | directions | heights y |
  |---|---|---|---|
  | 1 | 1, plus the centre | 8: +z, +x+z, +x, +x-z, -z, -x-z, -x, -x+z | centre 0/2/4, the 8 around it 0/1/2 |
  | 2 | 2 | 8, turned 22.5° | 0/2/4 |
  | 3 | 3 | 8 | 0/2/4 |
  | 4 | 4 | 8, turned 22.5° | 0/2/4 |
  | 5 | 5 | 8 | 0/2/4 |

  Inside a ring it goes height by height (all directions at the first height, then the next). Riding: the first
  height only. At most 123 candidates (41 riding).
  - It stops after the first ring with a candidate that is both *found* and *good*. After ring 5 with none good: if
    `fallback` and something was found, it takes the best found; otherwise out = input and it returns 0.
- **One candidate** `main+0x3025930`:
  - the ground under it: `main+0xA46090(..., 1, ...)`;
  - a line-of-sight ray `main+0xA47B40` from the saved point + half Link's height to that ground + half his height
    (height from `main+0x601D80`); blocked → rejected;
  - good = `main+0x3025B70`: straight or L-shaped sweeps (`main+0x3025C90`) between the two;
  - the best so far: good beats not good, then the nearest.
- **Nothing checks that Link could walk there** beyond that ray and those sweeps. That is how a point gets past a wall.
- **In game:** a load that put Link past a wall matched a ring-5 candidate exactly (direction +x-z, height 4, landing
  on the ground just above it), so the point itself and rings 1–4 had all failed; other spots reloaded exactly where
  saved. Arrivals after Farore's Wind are its own warp, not this search.
  - Guess (not verified): that point was slightly below the nearby floor, inside collision. That would fail the
    near candidates, while rays and sweeps that start inside geometry pass through the wall behind it.
- **Not known:** what `main+0xA47390` checks. GameSafetyMgr (`main+0x32857B0`, component 28) handles the story's
  NoEscape areas (`StartPos_` anchors; 28 entries in RSDB `GameSafetySetting.Product.111`); what it keeps is in
  [The safety section](#the-safety-section-gamesafetymgrs-setting-and-flags).

**The mod's preview** (`features/views/savepos.cpp`, scene > save position):

- AutoSaveMgr is found among the current scene's components by its update (`main+0x32762B0`) in its vtable; slots A
  and B are read from it and drawn, the one SavePos takes marked.
- Where a load would put Link: `main+0x945310(link_actor(), &pos, &out, NULL, 0, 0)` with pos = the slot SavePos
  takes; `out` is 3 floats, it returns found. Riding Epona the game passes a riding info (built by `main+0x30256C0`);
  the preview always searches as on foot.
- **Link's own body is part of the scene the search sees.** On a load he stands on the point; elsewhere his body can
  be taken for ground or block a sweep. So the search is run while he stands on the point and that answer kept when
  he walks off; a point he isn't on is searched as it is and marked approximate.
- **It tests today's geometry, not the reloaded scene's:** a moving block will be back at its starting place after
  a load, and actors placed since will be gone. The preview is only exact on static map collision.
- Cost: up to 123 candidates, each with ground casts, a ray and sweeps, so it's run only when the point changes (at
  most every few frames while it moves) and refreshed now and then while Link stands on it.
- **1.0.0 (v0; found 22nd November 2026):** `main` was dumped from Lichii's memory (its exefs `main` is `ZBIC`
  compressed): MOD0 at `main+0x3BE705C`, main at `0x80FC1000` that run (the base that puts the most vtable entries
  on `pacibsp`). AutoSaveMgr's update is `main+0x3217250` (v131072's `0x32762B0` matched by masked signature; same
  code but for its global loads), its vtable `main+0x4B3B5F8` (v131072's `0x4BA0848`, all six matchable slots the
  same). The safety search is `main+0x9444A0`, identical but for its GOT load; both callers match (`0x9443B0`,
  `0x26691F0`). The scene manager `[main+0x4E271E8]` and event state `[main+0x4E243E0]` are 0x70460 below v131072's,
  as the other bss slots are ([Actors, their life and position](actors.md#actors-their-life-and-position)). In game: the scene's entry 12 was AutoSaveMgr with slot B set and `EvtWait`
  at `+0x1DC`, and the event state is the event manager object (`[[main+0x4C183E8]]`). Player fields
  (`+0x13D0`, `+0x1948`, the actor's `+0x31C` / `+0x330` / `+0x348`) are used by as many instructions in both builds.
- **AutoSaveMgr (`features/views/savepos.cpp`):**
  - Verified in restart-point handoff (`1.0.0`: `0x6DC870..0x6DC8B0`, `1.1.1`: `0x6082C4..0x608304`):
    `AutoSaveMgr` is `scene->components[12]` (`[scene+0x58] + 12 * 8`), checked against `vt_autosave`
    (`1.0.0`: `0x4B3B5F8`, `1.1.1`: `0x4BA0848`).

## The safety section: GameSafetyMgr's setting and flags

*V131072; from the disassembly, the two values read in game; 1.0.0 checked in game.*

What a minigame, a boss fight or a story section turns off (saving, warping, ...) is one **GameSafetySetting**: a row
of RSDB `GameSafetySetting.Product.111` (28 rows), named by a Challenge (`GameSafetySetting`, or a step's
`ReplaceGameSafetySetting`). GameSafetyMgr, the scene's component 28 ([The scene's managers](maps-and-warps.md#the-scenes-managers)), holds the one applied. The **safety**
and **safety flags** watches read it (`game/safety_mgr.cpp`).

- **The manager:** vtable `main+0x4BA1058`. Slot 8 (`main+0x3286630`) is its name getter (`adrp x0; add x0; ret`,
  giving `GameSafetyMgr`; the only function in main that returns that string), slot 6 is `main+0x32857B0`. The mod
  finds the component by this vtable (`vt_safety_mgr`), entry 28 first, as it finds AutoSaveMgr ([Where a load puts Link](#where-a-load-puts-link-the-restart-point-savepos-and-the-safe-place-search)).
- **`+0x54` (u32): the applied setting's `NameHash`**, MurmurHash3_32 (seed 0) of the row's name: the file name of
  `Work/Game/GameSafetySetting/<name>.game__GameSafetySetting.gyml`, not the whole path. All 28 names are in
  `game/safety_mgr.cpp`; the test (`tests/test_safety.cpp`) hashes each one.
- **`+0x50` (u16): that setting's switches, packed** by `main+0x3285B50`..`0x3285C40`, which looks the row up by the
  hash. Bit 0: a Challenge entered an `IsMiniGame: true` step (`main+0x2CF1160` sets it and writes the hash). Bit 3:
  a safety section is active. Then the row's fields: bit 5 `IsCheckSafetyArea`, 6 `IsDisableSave`, 7 `IsDisableWarp`,
  8 `IsDisableAutoPlacement`, 9 `IsDisableOpenTreasureBox`, 10 `IsDisableGrab`, 11 `IsDisableBoot`,
  12 `IsDisableTimeProgress`, 13 `DoSaveWhenEnd`, 14 `IsDisableLoadingPause`, 15 `IsNoDispErrorForTemporarySave`.
- **A field left out of a row has its default, and several defaults are true.** `IsDisableSave` is (read at
  `main+0x5A2288`), which is why only `Common_DisableWarp` writes `IsDisableSave: false`.
- **In game (1.1.1):** with a `MiniGame_TimeStop` challenge running, `+0x54` read `0xFAE899F0` (that name's hash)
  and `+0x50` read `0x14C8`: bits 3, 6, 7, 10 and 12. The row sets `IsDisableTimeProgress: true` and
  `DoSaveWhenEnd`, `IsCheckSafetyArea` and `IsDisableBoot` to false and leaves the rest out, so `IsDisableWarp` and
  `IsDisableGrab` default to true as well. The manager's first word was `main+0x4BA1058`.
- **Not known:** bits 1, 2 and 4; why bit 0 was clear in that read (the step may not have been an `IsMiniGame` one);
  what the two values hold when no section is active.
- **1.0.0** (22nd November 2026, from a memory dump): the vtable is `main+0x4B3BE08` (v131072's matched: its entries
  are v131072's 0x5F080 lower, and slot 8 returns `GameSafetyMgr`). The packing (`0x3226AD0`) and the minigame bit's
  setter (`0x2C9D3B0`) match v131072's whole but for relocated addresses and another object's fields, so `+0x50` and
  `+0x54` are the same. In Lichii (22nd November 2026, read from memory) the title scene's 41 components had
  AutoSaveMgr at entry 12 and GameSafetyMgr, with this vtable, at entry 28, both values 0.
- **Checked in game on 1.0.0** (22nd November 2026): the mod found GameSafetyMgr at scene entry 28 by this vtable,
  and the watches followed the slingshot minigame. Outside any section, after it, the manager held flags `0x0040`
  (save) and name hash 0.
