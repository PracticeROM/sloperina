# Collision shapes, hitboxes and guarding

Air walls, the physics bodies behind hitboxes and hurtboxes, and what decides a guard. The map's own collision
mesh is in [COLLISION.md](../COLLISION.md).

## Air walls: where they are and what they do

- **Data:** `tools/airwalls.py` builds `data/airwalls.json` from the layouts (`romfs/Banc/<Area>/<Map>_Static|_Dynamic
  .bcett.byml.zs`, the map name is the save's "map" string) and the actor packs (`romfs/Pack/Actor/<Actor>.pack.zs`, a
  SARC). Each placed actor whose name contains `AirWall` has `Translate`, `Rotate` (radians, X Y Z; applied as
  Rz Ry Rx like sead's makeR) and `Scale`. Its shape comes from the pack: PhysicsParam `ControllerSetPath` →
  ControllerSetParam `ShapeNamePathAry` (follow `$parent`) → ShapeParam `Box` (Center + OffsetTranslation,
  HalfExtents) or `Cylinder` (CenterA, CenterB, Radius). 3504 walls in 71 maps; 236 Polytope/PhshMesh/Cone shapes
  are left out.
- **What a wall does to Link** comes from the collision filter in `Phive/Config/PhiveConfig.byml` (in
  `romfs/Pack/Bootup.Nin_Ounce_NVN2.pack.zs`), not the rigid body's mask alone. A shape's layer hit mask is the
  RigidBodyEntityParam `EnableLayerHitMask` (none = `HitAll`) ANDed with each of its `MaterialPresets`'
  `LayerHitMaskEntity`; its sub-layer hit mask likewise from `EnableSubLayerHitMask` and the presets'
  `SubLayerHitMaskEntity` (masks by name in `LayerHitMaskEntityCollection` / `SubLayerHitMaskEntityCollection`,
  bit n = entry n of `LayerEntityCollection` / `SubLayerEntityCollection`). Link on foot is layer `Player`,
  sub-layer `Unspecified` (Player_Base `CharacterMatterRigidBodyParam/Player`); climbing he's `ClimbingPlayer`.
  - It stops him if both masks have his bits: 1067 walls. Those whose presets carry the `Unridable` shape tag push
    him off, as he can't stand on them: 246 (`FldObj_AirWall_Player_Unridable`, the moving `PushAirWall_Box`); the
    ledge in front of the Forest Temple (SacredForestMeadow_Child, A and B below) is one. The other 821 are plain
    invisible walls (`FldObj_AirWall_Player`, `_Cylinder`, `_GenerateNavMesh`, `Common_Cube`, `All`, `Base`,
    `NoHitFootStep_Cube`, `ExcludeNpc*`, `HitBomb_Cube`), e.g. round the rocks in the Lost Woods.
  - The rest don't touch him on foot, whatever their mask: `HitOnlyCharacter` walls (enemies, NPCs, the doors'
    `PushAirWall_DoorFront`), `Material_AirWall_ForCamera` (`HitOnlyCameraBodyAndSight`), and walls with no mask
    whose rigid body or presets leave out `Unspecified`: the animal, cucco, horse, rolling rock, hookshot, bomb and
    hiding hole walls. `FldObj_AirWall_ClimbPlayer` (`AirWallForClimb`, sub-layer `ClimbingPlayer` only) stops him
    only while he climbs.
  - `tools/airwalls.py` stores this as each wall's `"link"` (`push`, `block` or null); the menu shows each kind
    on its own (scene > environment).
- **`FldObj_AirWall_Player_Unridable`:** a 4 x 4 x 4 box sitting on its origin (centre +2 up), scaled per
  placement, `HitOnlyPlayer`. In SacredForestMeadow_Child the temple ledge has two:
  - **A (Dynamic):** origin (-6.94, 118.49, -117.60), scale (1.46, 2.87, 2.87). It covers x -9.87 to -4.01,
    y 118.49 to 129.99, z -123.35 to -111.85. It sits on top of the ruin wall in front of the entrance (the screen
    overlay lines up with it).
  - **B (Static):** a 30-unit cube at (-8.67, 122.87, -128.83), tilted 15 degrees about x, above and behind A.
  - Both are in memory once each as f32 position triples (A at `0x215c6ce600`, B at `0x215c658500` this session).
- **The view** (scene > collision > show air walls): `airwall.py` projects every wall within 60 units with the render camera ([The render camera](camera-and-rendering.md#the-render-camera)) onto a
  pair of see-through click-through windows over the picture: front faces filled on one at the "wall opacity" setting (scene > collision) (default 15%; Tk's `-alpha` and `-transparentcolor` work together), outlines on the other
  at 85% (back edges dashed). Redrawn up to 60 times a second. Cyan = stops Link, red = Link's inside it, violet
  = other kinds. (The native view adds amber for the walls that push him off.) Walls further from the camera than Link get his silhouette cut out (a capsule from his feet,
  `airwall.LINK_SIZE` by age from the map name, filled with the key colour), so he stays in front of them.
  - **Accuracy:** checked against a screen recording while panning (`pan` capture, 160 frames). Link's feet
    project onto his feet in every frame, still or at 95 degrees/s, and the picture trails the camera data by only
    about 0-50 ms.
  - **It can't hide behind scenery:** the overlay has no depth for the game's picture. Doing that needs the map's
    collision (the placed actors' `romfs/Phive/Shape/*.bphsh`, 5877 files, a compressed Havok mesh format, not
    decoded yet) and a ray test per line.
  The "air wall" watch shows Link's depth (physics point) and which face is nearest, relative to the face he went in
  through: back, THROUGH, up, down, side.

## Hitboxes, bump boxes and invincibility

*1.1.1; drawn in game, 27th November 2026; 1.0.0 not checked.*

- **The two Havok worlds** (Havok 2025.2, hknp): game/phive.cpp's path (`[[[[phive_mgr]+0xC0]+0xC8 + 8 w]+0xE0]`) gives
  world 0, the solid bodies ("entities"), and world 1, the sensors. Bodies are 0xC0 bytes, 42 to a block, the blocks'
  pointers at `[world+0x48]`, the capacity at `+0x130` (6144 and 10240 in Hyrule Castle's grounds, about 500 and
  600 in use).
- **A body:** its transform at `+0x00` (three columns of four floats: world = c0 x + c1 y + c2 z + the position at
  `+0x30`); flags `+0x50`; id `+0x58`; `+0x5C` a collision filter word that isn't phive's layer; its bounding box from
  `+0x60` (max x y z, then min z x y; FLT_MAX while it isn't in the world); its shape `+0x78`; motion id `+0x80`;
  phive's own object for it (the "owner", game/phive.cpp's controller body for Link) `+0xB8`.
- **The owner:** `[[owner+0x108]+8]` its actor (none for some: one of Link's AttackAll sensors, a fire); `+0x120` its
  layer hit mask (bit n: layer n of PhiveConfig's LayerEntityCollection, or LayerSensorCollection for a sensor; the
  file's EnableLayerHitMask, e.g. HitToPlayer `0x80004` on a Deku Baba's AtkHead, 0x7FFFFFF Default where the file
  gives none); `[[owner+0x150]+8]` its own layer, the low five bits an index in the same collection (the top bits
  are flags: 0x84 for an enemy's Character bodies), `[[owner+0x150]+0xC]` a number the same on all of an actor's
  bodies (Link's 0x20), even where the actor isn't at +0x108. Checked over every body in a capture: Link's character
  controller Player (3), his sword PlayerAttack (7), NPCs' and enemies' bodies Character (4), their targets Enemy /
  NPC, a Deku Baba's head and a Deku Scrub's nut EnemyAttack (8), chemistry ChemicalObject / ChemicalElement, areas
  GeneralArea. The owner's class: 1.1.1 `main+0x4C34658` (CharacterMatterRigidBody, game/phive.cpp's `vt_cct_body`: every
  character's controller), `+0x4C378C0` (other entities, ragdoll parts), `+0x4C37D20` (sensors).
- **A shape** (hknpConvexShape and kin): its size `+0x08`; (offset, count) pairs, each offset from the pair itself:
  points `+0x38` (12 bytes each), planes `+0x40`, faces `+0x48` (4 bytes: first index u16, count u8, an angle u8),
  face point indices `+0x50` (u8); its convex radius `+0x68`. One point: a sphere round it; two: a capsule (a Deku
  Scrub's TgtBody: (0, 0.5, 0), (0, 0.2, 0), 0.6, as its ShapeParam says); more: boxes (vtable `main+0x48936E8`, 8
  points, 6 faces), cylinders as polytopes (`+0x4893780`, 32 points, 18 faces), hulls (`+0x4893AE8`, Link's
  controller prism). Every decoded face is planar. Meshes and compounds (scenery) have other layouts.
- **Switched on, and collected:** a body can stay in the world switched off: phive's set-enabled (`main+0x15B800`,
  what OneShotSensorHitAtSensorOff ends in through `main+0x8D56F0`) keeps it in bit 6 (0x40) of `[owner+0x70]`, set
  for off (a request in flight sits in `[owner+0x60]`: `+0x84` the state, `+0x100` bit 2 pending). A Deku Baba's
  AtkHead read off between bites (`0x...960`). A sensor's contact collection, its controller unit's
  ContactCollectionName ("Atk", "Tgt"), is at `[owner+0x158]`; the castle grounds' wagon horse (Animal_Horse_Wagon,
  its layout Hash's low half `0x4E501C67` is the owner's `[[+0x150]+0xC]`) has an AttackAll capsule 1 m round, switched
  on, mask Default, and none: Link stood in it unhurt. One of Link's own AttackAll sensors has none either. So the
  hit view, like gz's of the game's AT / AC / OC lists, draws only bodies switched on and sensors with a collection.
  Where an attack's power is kept (ExecuteSensorHitSetupAttack, `main+0x8D28C0` → `main+0x8D29C0`: into slot
  objects of the collection's, `+0x80` on, fields `+0x190` to `+0x1A4`, through `main+0x2EA53D0`) isn't read.
- **A bomb's blast** isn't an attack sensor: Item_Bomb has none (only Object, ChemicalObject and PerceptionEmitter
  sensors). Its explosion is its chemistry's ExplodeBlast element (BombFruit_ExplodeBlast, ElementType 3011306755,
  Size 4.3), which the game puts in the sensor world as a sphere of that radius on the ChemicalElement layer (12),
  the bomb its actor, switched on, with a contact collection, for one frame (seen held in Link's hands, 27th November
  2026: the frame before the fireball). The lit fuse is a much smaller element on the same bomb. 14 actors' packs have
  an ExplodeBlast (Item_Bomb, Item_Bombchu, Obj_BombFlower_A_01 / A_04 and the Death Mountain one, Enemy_Dodongo
  (4.5), Enemy_BabyDodongo, the Dodongo boss's, Enemy_Beamos (and For_High_Place), Enemy_Amos (and AlwaysRespawn),
  Enemy_MiddleBoss_FlareDancer, Npc_Hylia_ImperialSoldier_Bomb); none smaller than 4.3. Nothing a pointer from the
  sensor's owner, contact collection or actor holds the element's type, so the module goes by the actor's name and
  a radius of 2 m or more. Other elements (water, torches' fire, light) are left out. The remote `button <0..3>
  [item]` (game/pouch.cpp) reads or sets an item button: 2 is ZR (`SlingShot`, `Hookshot`, `Bomb` by name).
- **An actor put away keeps its bodies:** a bombchu that has gone off isn't deleted: its actor goes to state 6 (as an
  enemy that hasn't appeared yet) and its character controller stays in the world, switched on, where it fell (seen
  27th November 2026, 400 frames on). So bump boxes and hurtboxes count only for actors in state 4 or 5; attacks
  aren't held to it (a blast's last frame; switched off ones aren't drawn anyway).
- **Link's items** (27th November 2026, used from ZR): each a PlayerAttack sensor that the game switches on while it
  can hit: a Deku Nut's 4 m flash (from the frame it bursts), Din's Fire (ExpandFireField, its own sensor, and a fire
  element), the boomerang for its flight (switched off when caught), a slingshot seed in flight (a 5 to 10 cm
  capsule). The nut's and Din's Fire's have no contact collection, so Link's own aren't held to it. Spent ones are
  put away (state 6: nuts, Din's Fire, the boomerang's) with the sensor still on, so attacks too count only for
  running actors (not a bomb's blast). The boomerang's AttackAll sensor stays on in Link's hand: only PlayerAttack
  counts for his things. Arrows (Arrow_Atk_0, PlayerAttack) not tried (adult).
- **What's an attack, a bump:** the files' sensors (tools: every RigidBodySensorParam) put an enemy's attack on
  EnemyAttack (226 of them with no EnableLayerHitMask), NPCAttack (moving spikes) or AttackAll (cuccos, Epona,
  falling rocks, crazy floor tiles); its mask has Player (bit 2) while it can hit Link. A character controller's
  mask (`0x3FBEFF`) hits Player; ragdoll parts have 0 or ground-only masks (`0x298365`).
- **Invincibility:** the Life component `L = [[actor+0x270]+0x2B8]` has two queues of reasons (u32 name hashes,
  rings: array `+0`, capacity `+8`, first `+0xC`, count `+0x10`) at `L+0x1C28` and `L+0x1C60`: either count over 0 is
  invincible (QueryIsInvincibleAny, `main+0x2A32460`: `[L+0x1C70] > 0 || [L+0x1C38] > 0`). They're LifeParam's
  InitInvincibilityType (an enum: None, `0x1A1CFA7E` into the first ring, `0xBA2AC343` into the second, the "no
  damage reaction" one, QueryLifeIsInvincibleNoDamageReaction), pushed by the component's setup (`main+0x8D9310`)
  with the reason `0xE89F6A7C`; AI nodes add and remove others. `L+0x1CA0` sums it up (0, 1, 2) with life
  (`+0x1CA8`) and max (`+0x1CAC`). The pair of reads appears 9 times in each build (the same offsets on 1.0.0), and
  1.0.0 pushes the same reason (`main+0x50E214`). A third queue, timed reservations (0x14 bytes each), is at `L+0x60` (count `+0x70`,
  ExecuteLifeReserveInvincibility, `main+0x2E47B40`): not read.
- **Link's invincibility after a hit** isn't in those: `[L+0x230]` holds timers (set through `main+0x2F7E270`, as
  Farore's Wind's and a revival fairy's are), four slots of 16 bytes from `+0x50`, the first float the time left:
  30 when a Deku Baba bit him, down to 0 in about 16 frames (the second float is last frame's, and keeps its last
  value). Sampled every 2 frames through two bites (his life 80 to 78, refilled by infinite health); the rings
  stayed empty.
- **The game's default life:** an actor whose LifeParam names no LifeParameters has `Default`'s MaxLife 100. Of the
  697 actors with a Life component, 425 have InitInvincibilityType `0x1A1CFA7E` (all NPCs, Deku Scrubs, Bongo Bongo's
  hands, signs, switches, trees); those are the "100/100" ones. Enemy health and the actor browser leave out an actor
  with no Death component, or whose start-up invincibility is still there.
- **The boomerang's sensors:** while Link holds it, only a TgtHitAll hurtbox (layer 6, his number). Thrown
  (a tap of ZR), it leaves his hand about 10 frames later and its PlayerAttack sensor (layer 7) comes on 2 frames
  after that: a 32-point convex shape, radius 0.05, more than 40 faces. 13 frames later an AttackAll sensor (layer 10)
  joins it, and all three change from Link's number (`0x1E`) to the boomerang's own. Caught, the PlayerAttack one goes
  off; the AttackAll one stays on in his hand (so Link's AttackAll sensors are left out).
- **A Lichii hang** (twice today, once on 25th November): about 2 s after an enemy was spawned (a Wolfos, then a Deku
  Baba), Lichii's GPU thread stopped ("Waited N s for the GPU thread to submit tick ..."), right after it logged
  "ASTC GPU decodes" and built a pipeline on the GPU thread; the module's game thread ran on until it stalled behind
  it. Other spawns of the same actors were fine.

## Bodies taken out of the world

*1.1.1; checked in game, 27th November 2026; 1.0.0 not checked.*

- After a save loads, a set of Link's bodies stays where he was placed: an entity capsule (0.35 m), a hurt capsule
  (0.4 m), attack sensors and more, the Player actor's, switched on (`[owner+0x70]` bit 6 clear), contacts set, and
  never moved again. hknp keeps them in its body arrays; the hit view drew the hurt capsule as a blue box at the
  spawn point. A Gossip Stone's spare bodies, one of Ingo's, one of Navi's and one of the Deku Shield's are the same.
- What they share is `[owner+0x70]` bits 25 and 41. Phive's removal (`main+0x4D8F80`) clears bits 15 and 10 and sets
  25 and 41; its add (`main+0x4DAB20`) sets 10, 32 and 25, and 15 unless switched off; the world's step (functions
  round `main+0x281D0`) clears 25 and 41 once it has dealt with the change. Bit 15 is only awake: Link's live
  hurtbox loses it standing still.
- The contact pass (`main+0x354EC0`, at `+0x354FA4`) drops a pair where either owner (`+0x110`, `+0x118` of the
  pair) has bit 41, through `main+0x3503F0`. So bit 41 is out of the world, whatever bit 6 says; the hit view treats
  it as switched off. Of 636 bodies in Hyrule Field, the 19 with bit 41 were all such spares.
- Collisions switched off the other way, ForceNoHit (`[owner+0x70]` bit 11, or `[[owner+0x60]+0xF8]` bit 0 while
  that request's `+0x100` bit 19 is set; see the levitation notes), leave a body in place too: a spawned Stalfos
  kept a 0.3 m Character capsule (state `0x300100001c80`, bit 6 clear) where it had been while it walked on, drawn
  white. Of the switched-on bodies in Hyrule Field only the camera's PerceptionEmitter and a removed spare of
  Ingo's had bit 11; the hit view leaves these out as well.

## Collectables' pickup sensors

*1.1.1; checked in game, 27th November 2026; 1.0.0 not checked.*

- A drop (a spawned `Obj_Rupee_Green`, `Obj_Rupee_Red`, `Obj_Heart`, `Obj_MagicJar_Small`) has a body in the entity
  world (SmallObject layer, a 0.1 m capsule or a 0.2 m sphere for the heart, its hit mask without Player: it lands
  but Link doesn't bump it) and a sensor on the sensor **Object** layer (0), its own shape (32 points), hit mask
  all, with a contact collection: what Link's body sensors touch when he takes it. Link's `ForArea` sensor (Player
  layer, a 0.4 m capsule 0.4 to 1.5 m up) has the sub-layer mask HitToArea: areas only, not pickups.
- Pots and other breakables have Object sensors too, so features/views/hitview.cpp tells collectables by name: `Obj_Rupee_`,
  `Obj_RupeeToken`, `Obj_Heart`, `Obj_MagicJar`, `Obj_ArrowBundle`, `Obj_DekuNut/Seed/Stick`,
  `Obj_ScrubBusinessSeed`, `Obj_Fairy`, `Obj_Bomb`, `Obj_Bombchu`, and the animals `Animal_Insect`,
  `Animal_Kokiri_Insect`, `Animal_Fish`, `Animal_Butterfly`, `Insect_` (any of their sensors on the Object,
  SmallObject or target layers). Bugs and fish weren't near to check.
- Spawned drops in Hyrule Field sometimes fell through the ground (a heart and a magic jar ended 13 to 17 m below).

## When an actor is guarding, and enemies' guards

*1.1.1; checked in game, 27th November 2026; 1.0.0 not checked.*

- **The Guard hold event.** `QueryASGetHoldEventGuard` (`main+0x2984F80`, Dark Link's AI uses it) reads the actor's
  animation: `[[actor+0x270]+0x40]` the AS component, `+0x18`, `+0x18` its slots (count `+0x18`, array `+0x20`,
  0x48 bytes each), each slot's `[+0x58]` hold events, bit `0x10` of their `+0x40` the Guard event. Seen on for
  Link while he guards (slot 1) and off otherwise; on for a Stalfos in 112 of 210 frames while Link swung at it,
  which took no damage then (it took hits when it wasn't).
- **Not the BSA's request.** `ExecuteBSASetIsRequestedGuard` sets bit `0x20` of `[[[actor+0x270]+0x188]+0x24]` (the
  BSA component, `main+0x974EB0`); a Stalfos guarding never had it.
- **Enemies' angle:** every enemy pack that has DamageParameters (145) has `GuardableAngleMaxDeg` 100 (the
  default), Link 120; enemies have no MoveShield parameters. A Stalfos guarding with Link placed beside or behind it
  was square to him again (within 2°) before his sword was out, ten frames on, so side blocks couldn't be measured;
  drawn as 50° each way from its front. The Stalfos's own `GuardMaxAngle` 105 and `QuickGuardProbability` 0.5
  (StalfosParam) are its AI's. Its `AntiOverlapShield` (a Character body on its Root bone, HitOnlyPlayer) is a bump
  box. Dark Link: `GuardableAngleMaxDeg` 100 as well, Link's `Player_ReflectShield` capsule and a shield actor of its
  own (`Weapon_Shield_DarkLinkShield`); not seen in game.
- Remote `guardbits <actor>` (debugging): those bits, its facing (from its rotation at `+0x328`) and life.

## Open

- Collision view (gz's): shelved. The collision files are decoded (`tools/phive.py`); the plan, costs and format
  are in [COLLISION.md](../COLLISION.md).
