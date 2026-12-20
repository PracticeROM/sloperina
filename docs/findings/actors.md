# Actors

The actor manager and what every actor has, then what the module does to actors, then particular kinds.
[Animals that drown](animals.md) and [hitboxes](collision-and-combat.md) have their own files.

## Actors, their life and position

*From the disassembly, v131072; checked in game 9th November 2026.*

- **The actor manager** `mgr = *(main+0x4E90D90)` (`+0x00` a mutex: lock `main+0x3C42460`, unlock `main+0x3C42470`).
  The live actors are in an intrusive red-black tree at `[mgr+0x38]`: node N has left `+0x00`, right `+0x08`,
  parent|colour `+0x10`; each node is at `+8` in an entry E (`E = N - 8`) with the actor at `[E+0x28]` and the next
  entry with the same key at `[E+0x38]` (an entry pointer, no -8). The game walks it in order under the lock
  (`main+0x29b2d10`, `0x880cd0`, `0xaa7e48`). No count was found (`mgr+0x28` or `+0x40` may be one).
- **An actor:** name `char *` at `+0x20` (`"Enemy_Gibdo"`, compared at `0x29eceac`), state at `+0x2C` (the walks
  skip below 2; 7..11 is dying, dead or deleted), world position (3 floats) at `+0x31C` (`QueryActorGetPosition`,
  `0x29a8940`), its rotation matrix from `+0x328`. Game actors share Link's vtable `vt_linkobj`.
- **Life:** the Life component is `[[actor+0x270]+0x2B8]` (vtable `main+0x4B4C460`, name "ライフ"); its parameter
  objects (vtable `vt_param`, s32 at `+8`) are the current life at `+0x1C10` and the max at `+0x1C18`
  (`QueryActorLife` `0x29afbc0`, `QueryLifeGetLifeByActor` `0x2a487a0`). So the `+0x1C10/+0x1C18` block in `game/link.cpp` is
  this generic component, not Link's own.
- **Checked in game** (SacredForestMeadow, Forest Temple): the walk finds 140-1000 actors; Link's life read this way
  matches `game/link.cpp`; Wolfos (9), Stalfos_Weak (18), Skulltula (2), Bubble_Blue (1) lose life as they're hit. Enemies'
  current/max objects are not `vt_param` objects like Link's (another kind, value also an s32 at `+8`).
- **Has it appeared?** The state at `+0x2C`: an enemy the game keeps waiting, alive and at full life, sits at **6**
  (Wolfos still in the ground, Stalfos before they drop, Poe sisters, Skulltulas before they come down) or 3, and goes
  to **4** (or 5) when it appears. Found by logging Wolfos before and after they jumped out, the two that stayed
  hidden as a control: also `+0x30` 8 -> 0, `+0x6E4` ffffffff -> 0 and `+0x518` 0x100 -> 0x42f changed with it.
- **1.0.0 (v0):** the manager is `*(main+0x4E20930)` (the slot's neighbours `frame_counter` and `camera_ptr` sit
  0x70460 below v131072's, and so does it): its singleton is made at `0xCCE6B0` (0x490 bytes), its constructor
  `0xCCE730` makes a mutex at `+0x00`, zeroes `+0x28` and `+0x40` and leaves the tree's root at `+0x38` null. The
  actors' fields are v131072's: 42 functions read the life through `+0x270`, `+0x2B8` and `+0x1C10` / `+0x1C18`,
  hundreds the position as floats at `+0x31C`. Without it enemy health showed nothing on 1.0.0.
- A dungeon keeps all its rooms' actors: Forest Temple had 32+ live enemies, so scene > enemy health keeps the 32
  nearest Link within 30 m. Its summary (`actors:` lines) goes to the log every 300 frames while it's on.

## A placed actor's layout entry, and what chests hold

*1.1.1; checked in game, 27th November 2026; 1.0.0 not checked.*

- Chests are placed as `Obj_TBox_A_01` and the like (`_NoBake`, `_A_02` to `_A_06`, `Obj_TBox_GlassTruth_A_01`,
  `Obj_HrlCity_Shop_TBox_A_01/02`) but run under another name: Hyrule Field's four are `TBox_Field_Iron`. What one
  gives is its layout entry's `Dynamic.Drop__DropActor` (238 of the 248 chests in all layouts): rupees
  (`TBox_Rupee_Green` to `_Gold`), dungeon keys, maps, compasses, `Item_*` equipment, `Item_ScrubBusinessSeed` (20).
  Nine also have `Drop__CheckActor` and `Drop__DropActor_Substitute` (a Deku Shield chest gives rupees once Link
  has one); the treasure chest game's have `GetEventName`, `DropViewActor` and `IsEnableRepeatOpen`. Ten have none
  (Inside Ganon's Castle's four `Obj_TBox_A_04` among them). Pots, grass, rocks, crates, beehives and a few enemies
  carry `Drop__DropActor` too.
- The layout stays loaded: an actor's PreActor `[actor+0x3D8]` (whose `+0x88` is its instance id, the layout's
  Hash) has at `+0xB0` its Dynamic dictionary as the BYML file's start (u64, "YB" version 7), the node's offset in
  it (u32) and its type (u32, 0xC1), and at `+0xC0` its Phive the same. Read so, Hyrule Field's chests gave what the
  Static and Dynamic layout files say (`Item_ScrubBusinessSeed` on the castle wall, `TBox_Rupee_Red` twice).
  game/actors.cpp's `actor_layout_string` reads a string from it; the actor browser shows it.
- An actor keeps its pack's name at `actor+0x260` (`Obj_TBox_A_01`, `Obj_TBox_A_01_NoBake`) beside its ActorName at
  `+0x20` (`TBox_Field_Iron` for both: the pack's `ActorNameRef`). The two are the same for most actors; they differ
  for chests, a chest's rupee (`Obj_Rupee_Red` from pack `TBox_Rupee_Red`) and a second Ingo
  (`Npc_Hylia_Ingo_003_Adult`). Data keyed by pack (interactions.json) is looked up by `+0x260`: a field chest's
  OpenTreasureBox range (a 0.5 m fan round its model box, all the way round, and Link's 2 m fan) then draws, its
  A prompt showing at the disc's edge. Its only client isn't a lock-on one: a chest can't be Z-targeted.
- **What stops Link at a chest** isn't settled. Its bodies (spawned `Obj_TBox_A_01` on flat ground): `Body` (Object,
  8-point box, hit mask none), `CloseBody` (GroundObject, 16 points, mask with Player, bit 6 set yet solid), the
  lid's (Object, a compound) and `AirWall` (GroundObject, hits SmallObject only). Link dropped on it stands 0.65 m
  up; with CloseBody's ForceNoHit on, 0.57 m; with all four on, still 0.57 m. Something else holds him there.

## An actor's AI nodes

*Verified in 1.0.0 and 1.1.1.*

- **Direct actor AI node traversal (verified in `1.0.0` & `1.1.1`):**
  - `actor+0x270 -> +0x48` (`AIComponent`; verified in `1.0.0: 0x9AC64`, `0x7530A0` and `1.1.1: 0xC76D4`; note `+0x50` is
    `PhysicsComponent`) `-> +0x28` (`AIControllerSet`, count `u32` at `+0x00`, entries `void**` at `+0x08`).
  - Each `entry+0x18` is an `AIControllerBase` (`+0x1F0 == actor`; `unit_cnt` `u32` at `+0x18`, `unit_slots` at `+0x20`,
    stride `0x18`, `unit = [slot+0x00]`).
  - Each `AIControllerUnit` (`1.0.0: 0x9CDCC`, `1.1.1: 0xC586C`, back-pointer `[unit+0x08] == ctrl_base`) holds `node_cnt`
    `u32` at `+0x28` and `node_slots` pointer at `+0x30` (stride `0x18`, `node = [slot+0x00]`, last-visited generation
    `u32` at `+0x0C` compared against `[unit+0xD0]`). Every attached camera action node has `[node+0x20] == state` (the player camera's,
    [The player camera](camera-and-rendering.md#the-player-camera)) and
    its node index (`u16`) at `node+0x1C`.

## Making an actor: the create request

*Both builds; 1.1.1 addresses, 1.0.0 in brackets.*

- **The call:** **`0x372A70` [`0x97FEB0`] `(mgr, const char *const *name, const arg *, handle *, u32 queue, 0, 0, 0,
  false, u32 *result, 0) -> bool`**, on the manager `sys_ptr(main+0x4E91888)` [`0x4E21428`] (not the actor tree's
  manager). It's what the AI node `ExecuteGenericRequestCreateActor` calls (vtable `0x49A0818`, Enter `0x26E62B0`); in
  1.1.1 the game also makes `FldObj_AirWall_Player_GenerateNavMesh_Dynamic` this way with no handle and queue 0,
  which is how debug > actors calls it. 1.0.0's: unique masked-signature match over 24 and 48 instructions (the whole
  function, 826 instructions, differs only in addresses); its manager slot from the matched caller, 0x70460 below.
- **The argument** (0xA0 bytes, zeroed): position `+0x00`, rotation 3x3 by rows `+0x0C`, scale `+0x30` (with flag 4),
  instance name `+0x40` (never NULL: `""`), flags `+0x98` (1 position, 2 rotation, 4 scale). The rest (links,
  overrides, a heap) stays 0, so a made actor has none of a placed one's map data.
- **What it does:** finds or makes the name's template from `RSDB/ActorInfo` (resident), asks for
  `Pack/Actor/<name>.pack` itself (asynchronously, shared with any copy already loaded), and queues the request for
  the actor workers. So any actor with a pack can be made on any map. The result code: 0 queued, 1 the manager isn't
  taking any (a map change), 2 no name, 3 no template, 4 setup failed, 5 no pack name, 6 no heap, 7 and 8 out of
  memory. A name with no ActorInfo row takes a template slot for good, so spawn actor by name or type only offers the 1856 enemies,
  NPCs, objects and items both versions have a pack for (`tools/actornames.py` writes `src/game/generated/actornames.c` from
  the dumps' romfs).
- **Checked in game** (24th November 2026, Lichii): a copy of a guidepost in Kokiri Forest (1.1.1), of a Deku Baba in
  the Deku Tree (1.1.1: running, life 2/2, killed by debug > actors > kill), and an Armos (`Enemy_Amos`, whose pack
  Kokiri Forest doesn't load) in Kokiri Forest on both builds: each in the actor tree 10 frames after the request,
  running, life 1/1. Not checked: what a made actor does without its placement data (NPCs with event flows, doors,
  bosses), whether made actors go with a map change, and memory limits after many.

## Killing an actor: the death request and the delete request

*Both builds; 1.1.1 addresses, 1.0.0 in brackets.*

- **The Death component** of an actor is `D = [[actor+0x270]+0x1C0]` (NULL where it has none); `D+0x18` is its actor.
  Every death goes through `0x3A8BB0` [`0x3EF850`] `(D, u32 reason, u32 sub, bool internal) -> bool`: false if `D+0x2C`
  bit 5 is set (rejects every reason), if the actor is already dying for an equal or higher reason, if the reason is
  16 or more, or if the actor's `DeathReasonProcedures` table (`romfs/System/CombinationDataTableData/*
  _game__death__DeathReasonProcedures`, chosen by its `Component/DeathParam`) has no cell for the reason or the cell
  says `IsIgnoreThisDeathReason`. Otherwise it records the request (a compare-and-swap on `D+0x20`: made for callers
  on other threads) and D's own update runs the procedure; an actor not running (state other than 4) with
  RequestDelete or RequestFadeOutDelete is deleted at once.
- **Reasons** (the reflected enum `game::death::DeathReason`, table `main+0x3EF8090` [`0x3E98BF0`]): 0 AI,
  1 ChemicalCriticalHitFire, 2 Drowned, 3 Eaten, 4 PickedUp, 5 Exploded, 6 Burned, 7 Unequiped, 8 FallIntoAbyss,
  9 PhysicsKinematicCollision, 10 LifeDepleted, 11 LifeCondition, 12 UpperCrushed, 13 SideCrushed, 14 Frozen,
  15 AutoPlacementMgr. No plain "kill". The game always passes sub reason 0.
- **Who sends one:** the void areas' node `HoldSensorHitInfoGiveAbyssActor` (a message, type `0x613B0000`, reason 8,
  that D's update `0x3A88B0` passes on); the AI node `OneShotDeathRequestDeath` (on its own actor) and
  `OneShotDeathRequestDeathToTargetActor`, which calls **`0x2D0A540` [`0x2CB69B0`] `(void **D, reason, sub) -> bool`**:
  it checks D's type, then `0x3A8BB0(D, reason, sub, 0)`, synchronously, on another actor. 1.0.0's is the only
  masked-signature match of 1.1.1's over 24 and 40 instructions.
- **FallIntoAbyss** is what debug > actors > kill sends (game/actors.cpp, `actor_kill`): the default and enemy tables fade the
  actor out and delete it, with no drop or death effect (the enemy table also clears its respawn flag), and the
  tables that ignore it (the dungeon bosses, Bongo Bongo, Volvagia, Dead Hand's hand, Skull Kid, the club Moblin,
  crack objects and some more: 18 of 112) refuse it, so their scripted deaths aren't skipped. LifeDepleted (the
  real kill, with drops) is ignored by 1 table only, but 78 wait for the AI's signal, so with life not at 0 an enemy
  might stay "dying"; Upper/SideCrushed would kill bosses outright. Not used.
- **With no Death component** (most NPCs and props, all scenery and the game's system actors; about 139 of 341
  Enemy_ packs have one, 161 of 997 Obj_, 32 of 379 Npc_, all Npc_Equipment*): the engine's delete request,
  **`0xA6490` [`0xC4FA0`] `(actor, u32 reason) -> bool`**, what `OneShotGenericDeleteThisActor` calls with reason 0
  (`OneShotGenericFarDeleteThisActor`: 3). False if the state is 7..11 or a delete was already asked for (`+0x30`
  bit 16) or a per-actor mask forbids it; otherwise it sets that bit and queues the actor on the manager, taking
  the manager's lock (`mgr+0x3C8`) itself when called from outside the actor system's threads. Unique match over
  32 and 64 instructions. It skips everything a death does: no respawn flag, no drop, nothing counted as killed.
  The mod only deletes Npc_, Obj_ and Item_ actors this way, never Link.
- **Checked in game** (24th November 2026, Lichii): a Deku Baba (taken; state 7, then gone: about 180 frames on
  1.1.1, under 800 on 1.0.0), the Deku Tree's spider web and its interactive part (taken, gone), Gohma (refused, on
  1.1.1), a Kokiri (no Death component: deleted) on both builds; the game ran on normally after each. Not checked: a
  room that opens once its enemies are dead, after one is killed this way.

## Moving an actor: the warp requests, and why fetch was dropped

*1.1.1 addresses, 1.0.0 in brackets.*

- **Tried for debug > actors > fetch** (the chosen actor to Link), not kept. The AI nodes that teleport actors
  (`OneShotWarpToHomeMatrix`, `OneShotWarpNpcFairyToTagetPosAndRot`, `OneShotPoeWarpTo`; a node's execute is the
  vtable entry 0xA0 bytes after its name function's) go through **`0xC6FB30` [`0xC35500`] `(actor, const float m[12],
  bool)`**: m is 3x4 by rows, the position in the fourth column. It calls the physics body's warp
  **`0x4C6630` [`0x665790`] `(physics [[actor+0x270]+0x50], const float pos[3], const float rot[9], bool)`** (NaN in
  `[0]`: keep that part as it is; the actor is `[physics+0x38]`): it stores the matrix at `[physics+0x20]+0x1D0` and
  sets bits 0 and 1 of `[physics+0x20]+0x228` (pending). Only if that returns false does `0xC6FD60` write the actor's
  own request (position `+0x358`, rotation `+0x364`, clearing bit 15 of `+0x4A8`). The actor's rotation is 3x3 by rows
  at `+0x328`, after its position at `+0x31C`. Both matched uniquely over 24, 40 and 64 instructions.
- **In game** (1.1.1, 24th November 2026): taken every time, but nothing moved. A gossip stone (static), a Kokiri
  (40 m away, its AI schedule), a Deku Baba and a Skullwalltula (their AI): `+0x31C` stayed put and the body's
  pending bits stayed set for good (logged for 40 frames). So the physics only applies a warp to bodies it steps
  freely; one left pending could fire later, which is why fetch isn't offered. Not tried: loose things (items,
  pots, bombs), which may be the ones it works for.
- **Teleporting distant / LOD-paused actors (`PhysicsComponent::forceSetPosAndRot` `main+0x4C6630` [`0x665790`]):**
  - `forceSetPosAndRot` writes the new 3×4 matrix into `[phys+0x20]+0x1D0` (setting dirty bits `[phys+0x20]+0x228 |= 3`)
    and calls CCT `setPos`, but **does not write `actor+0x31C` (`A_POS`) or `actor+0x328` (`A_ROT`) directly**.
  - Actors with `LODParam` `UsePhysicsPause: True`, `CalcSkipRescueDistance: 50.0` (`NpcCommon`), and
    `IsPhysicsPauseDuringActorPause: True` (`Animal_Cucco_CatchCucco`) stay paused (`state = 5`) when far from Link
    (e.g. a Kakariko Cucco on the surface ~71 m from the underground grotto), so their physics-to-actor sync never runs
    if `A_POS` isn't also updated immediately. Writing `A_POS`/`A_ROT` alongside `forceSetPosAndRot` lets LOD wake the
    actor (`state 5 -> 4`) within ~2 frames so the load's `Phase::Actors` and `Phase::Held` work cleanly in grottos too.

## Where Link can talk to or act on an actor: attention clients

*1.1.1 files; checked in game 26th November 2026.*

- **The files:** an actor's ActorParam names `Components.AttentionSenderRef`, an AttentionSenderParam whose
  `ClientList` names attention clients (`Attention/ClientParam/*.game__attention__ClientParam`, in the actor's pack or
  `Pack/ResidentCommon.pack.zs`; NpcStandard_Talk etc. there). `$parent` chains merge key by key.
- **A client:** `ActionType` (what A does) and `AttentionType` (Action, or LockOn: only while Z-targeting), MurmurHash3
  of names found by hashing main's strings: Talk 171795720, Check, Grab, Lift, Take, Ride, OpenDoor 4203576013,
  OpenTreasureBox 3246976983, OpenShutter 3911446764, OpenChainLock 3248323484, OpenForEvent, BringAlong 1400088906,
  Touch, PullOut, PutIn, UseBeansHole, GrabSword, DiggingHoleTour, BlueFishTarget, BlueFireTarget; Action 4120604650,
  LockOn 3016662870. Its `CheckList` checks all have to pass; `CheckType` is the hash of the block's name after
  "CheckType" (AreaFan, AreaCylinderFan, AreaSphere, AreaBox, Line, Terror, GameData, RideHorse, Screen...).
- **AreaBox (the check: `main+0x2C565D0`, 1.1.1):** the actor's model box grown by `AttentionMin` on its negative
  sides and `AttentionMax` on its positive ones, moved by `Offset`, all in the actor's axes (+X its matrix's column 0,
  +Z its front). The model box is the actor's own, live: `actor+0x3B8` (min x y z) and `+0x3C4` (max), its whole
  model's bounds (the same offsets in 1.0.0: the same instructions at `main+0x2C0296C`), unless `ForceEditModelArea`
  gives `ModelMin / ModelMax`; one inside out falls back to those (0 by default). It isn't its physics shape: a
  broad shopkeeper's is x -1.62..1.63, y 0..2.24, z -0.31..0.47 where his standing capsule is 0.8 m round. No size is
  added. Once held, each side grows by its margin: `MarginMin / Max` with `ForceEditMargin`, else
  `AutoMarginLockOn` (1.0) for a lock-on client and `AutoMarginDefault` (0.1) for the rest (the check object's `+8`
  is 1 for the lock-on one; its margin vectors from `+0xB0`, 0x18 apart). The height band gets 1 or 1.5 m more for
  some riders / Link states (`[x0+0x10]`, `[[actor+0x270]+0x160]+0x79`): not followed here.
- **AreaFan** `AttentionFanRadius / Angle / Top / Bottom` plus `Margin*` (more once acquired) and `Model*` (unused unless
  `ForceEditModeArea`); `IsAreaExpandFromPlayer`: the fan is Link's (the actor has to be in front of him). Most NPCs'
  Talk: 2 m, 60°, 2 m over / 3 m under, 0.5 margin; their LockOn Talk: 3.5 m, 0.75 / 1.75. A sign (Obj_SignBoard):
  Link's fan 1 m AND the sign's own fan 1 m, 180° (its front half), so the angle is the whole fan's.
- **AreaFan (the check: `main+0x2C54430`):** reach = `AttentionFanRadius` + the model box's widest half (the
  largest of its x and z bounds, either way; 0.01 m with none; 0 with the check's `+0x39` set, IsIgnoreClientSize)
  + some per-state extra Link's components give (0 seen), + the margin once held, times a scale (1 for Link on
  foot). Angle: `atan2` of the actor in the fan's frame against `AttentionFanAngle` × pi / 180, so the whole
  angle either way; skipped while a lock-on holds with IsAngleCheckIgnoreWhileLockOn. Its margin as the box's
  (`MarginFanRadius` with ForceEditMargin, else AutoMarginLockOn / Default).
- **The survey:** 615 actors have clients with an action: Talk 688 clients, Check 211, OpenDoor 85, Lift 76, Grab 74,
  OpenShutter 37, OpenTreasureBox 13 (tools/interactions.py -> data/interactions.json, several minutes over every pack).
- **Measured in Gerudo's Fortress** (Npc_Gerudo_FortressGuard, Link placed facing her, the A prompt read off
  screenshots): Talk came up at 2.32 and 2.38 m, not at 2.42 m (the file's 2.0); with ZL held, Talk came up at 3.0 m
  (the LockOn client); walking backwards with ZL held it stayed at 3.72, 3.92, 4.10, 4.29 m and broke by 4.47 m (the
  file's 3.5 + MarginFanRadius 0.5). Both are about 0.4 m past the file: her model box's widest half (read then as
  her standing capsule's 0.4 m, which came out the same). So the reach is to her edge, the margin holds once taken
  up, and a lock-on's angle isn't checked then
  (IsAngleCheckIgnoreWhileLockOn). The remote `status` line's lock stayed 3 throughout: it isn't this lock.
- **What A acts on now (found in game, 1.1.1):** Link's components `[link+0x270]` hold at `+0x578` an object whose
  `+0x1A70` points to the do-action target's record: the actor at `+8` (again at `+0x98`, `+0x128`), set while the A
  prompt shows and cleared when it goes. Its `+0x1A60` points to the client ZL would take for an action: a lock-on
  client's record (vtable `main+0x4B29BC0`, the actor at `+8`, its checks at `+0x60` (count `+0x68`): for the
  shopkeeper Screen, Swim, Fan, Box, Line, Terror, in the file's order), ZL held or not; with none it points back at
  `+0x1A70` (3.4 m from a townsperson, facing him: `+0x1A60`; 2.4 m: `+0x1A70`). Found with remote's `findref`, comparing
  prompt and no prompt. Not the sender's reservation (`[[actor+0x270]+0x160]+0xAC`, its reserver handle `+0xB8`,
  SelectorAttentionSenderIsPlayerReservedDoAction `main+0x749340`): that's set when A is pressed. 1.0.0 not checked.
- **The fan's angle is either way of Link's facing:** the prompt stayed up 54 deg off (AttentionFanAngle 60).
- **Measured round Npc_Hylia_022_Shop_Child** (Treasure Chest Shop, facing world +X, his matrix's +X world -Z; Link
  placed by the remote, `+0x1A60` read through the GDB stub, binary search along rays, each try from far away): ZL
  took his lock-on Talk out to 4.48 m in front (box: 0.47 + AttentionMax 1 + Offset 3 = 4.47) and 1.61 m to his
  +Z side (box: -1.62 - AttentionMin 0), straight edges both (the same at 2, 3 and 4 m out); the -Z side is a wall
  at 1.6 m (box: 2.63). Once taken it held to 2.6 m on the +Z side, not 2.7 (1.62 + AutoMarginLockOn 1.0). His fan
  (3.5 + 1.63) never limited it. The near side is his counter. The camera matters: with it turned to face Link
  (the shopkeeper off screen) nothing was taken anywhere: the client's Screen check. Coming from inside, the margin
  makes every edge look further out: measure from outside.
- **Not checked:** spheres and cylinder fans (taken like fans: the model box's widest half added); the per-age
  overrides (`CheckOverrideParam`: AttentionFanRadiusChild / Adult...); the runtime's copy of the clients (the
  drawing goes by the files, by actor name, with the model box read live); a teleport's effect on held attention (placing Link at
  2.8 m after taking it up at 1.8 m showed no prompt).

## When a swinging door closes behind Link

*1.1.1; drawn in game, the market's shop doors, 26th November 2026.*

- The doors (Obj_Door_*, Obj_Kakariko_Door_*, ...: 39 actors, by AIInfo / event AI) run `AI/Door.root`,
  `Event/FieldDoor.event.root` or `PrivateDoorForNpc_Single.root` (AI.Global pack), all three through
  `_LocalModule_e4e2d47532fa`: `SelectorDoorCanClose` with `DoorRadius` 2.0 and `CloseWaitFrame` 135 (its props; the
  same everywhere), fed the door's perceive list (sense 0: every emitter it perceives).
- **The check** (`main+0x5E58A0`, the node's calc): for each perceived emitter, skip it if its distance squared (`+4`
  of the perceive data) is over `DoorRadius` squared, or (with flags in `[emitter+0x1E2] & 0x3FFC`) by affiliation;
  else, unless LogicOpen, the dot of (its position - the door's `+0x31C`) with the door's X axis (rotation column 0,
  `+0x328 / +0x334 / +0x340`) must be below 0 for it to count. Anyone counting holds the door open; with nobody, it
  counts `CloseWaitFrame` frames and closes.
- **The countdown** is the node's own f32 at `node+0x20` (1.1.1 `main+0x5E5A14` on): while anyone counts (and on its
  first run) it's set to CloseWaitFrame (read through the input pointer `node+0x30`), as is `+0x24`, with `+0x28` set
  to -1 (`main+0x5E5F50`, 1.0.0 `main+0x593A34`: the same instructions); with nobody, while it's over 0 it's counted
  down (`main+0x5ED3D0`), and at 0 the door closes (`main+0x5E5B38`). DoorRadius comes through `node+0x40`.
- **Where the nodes are:** two per door. The door's own root AI (RestrictedDoor_Single_InOutSeparateCondition.root,
  in the actor's pack) has the module (node 23, CloseWaitFrame 135, IsForceClose from QueryLogicGetBool
  "ForceClose"), made the first time the door opens and kept (a unit of its AIComponent controller then: unit 6 of
  11 for Obj_Door_ShopTreasureBox); it runs when the door was opened for an NPC. When Link opens it, his walk-through
  event (FieldDoor.event) runs its own, made for the event; nothing of the door's leads to it. So both are found by
  class: vtable `main+0x4AFBCC8` (1.1.1; 1.0.0 `main+0x4A96CF8`, calc `main+0x593380`), the calc at slot 39 (28 of
  the first 48 slots shared with the other AINB node classes); `[node+8]` its unit, the unit's `+8` its controller,
  whose `+0x1F0` is the door. features/views/interactview.cpp searches the heap for them, 6 MiB a frame, while a door is watched; seen
  to find the door's own in game.
- **What opens it** (the root's module `_LocalModule_49dbd032a361`, DoActionType 4): SelectorAttentionSenderIsPlayer
  ReservedDoAction (`main+0x749340`) on the door's attention sender `[[door+0x270]+0x160]`: reserved when its `+0xAC`
  is 1 and its `+0xB0` is `0x9AB0000` + the action (OpenDoor 4); the reserver through the handle at `+0xB8`
  ({`+8` the actor-table entry (`[entry+0x40]` the actor, its generation at `+0x48`), `+0x10` the generation}).
  PlayerReserved (the reserver has a player component, `[[actor+0x270]+0x358]`) opens it with Link's event;
  NonPlayerReserved opens it unless a logic bool says no; NotReserved runs the close check. The door's own entry is
  among its fields (`door+0x1B0` for Obj_Door_ShopTreasureBox), so **open door** reserves the sender with the door
  itself for 20 frames, then puts it back (not yet seen in game).
- **Whether it's open:** the door's AI sets the actor blackboard bool `IsOpenDoor` as it starts opening (OpenStart) and
  clears it as it starts shutting (CloseStart). The actor blackboard is `[[actor+0x270]+0]+0x10`: bool names (C
  strings) at `+0x190`, count `+0x188`; values a byte each at `+0x1A0` (count `+0x198`); flags `+0x1E0`, change counts
  `+0x1F0` (ExecuteBlackboardSetBool `main+0x7AC2E0`, vtable `main+0x4982148`: type 1 resolves the name there once and
  keeps the byte's address at `node+0x30`). Obj_Door_ShopTreasureBox has two: IsOpenDoor, IsOpenToInside. Read 1
  with the door open (remote `peek`), but it stays 1 after a door Link went through has shut: his event shuts it, and
  the door's own AI (whose close module would clear it) never ran (its count's node still all 0). So **door open**
  reads the pose instead: the door model's one bone, Root, which Obj_Base_Door_A's Door_Push_* / Door_Close_* swing.
- **Where they sit:** a unit's node list (`unit+0x28/+0x30`) leaves out its modules' nodes, but they're made just after
  their unit: the shop door's two SelectorDoorCanClose nodes (two per close module) at its unit + 0xAE0 / + 0xD00, in
  both its own controller (unit 6) and its event's (`[[comps+0x88]+0x50]`, unit 2). So the door's controllers' units
  are each followed by 0x4000 bytes looked through for the class: all four found at once, no heap search needed.
- **Link's event's close node:** under the event performer's controller (`[[comps+0x88]+0x50]`, +0x1F0 the door, 11
  units / 179 nodes at the event's start), its close module made partway through the event; the heap search (6 MiB a
  frame) was too slow to catch it, so the door's controllers' nodes are looked through every 6 frames instead.
- **Shutting at once:** the calc reads DoorRadius through `node+0x40`; pointing that at a 0 means nobody counts as
  near, and a count of 0 shuts it. Seen in game (26th November 2026): with all 4 of the shop door's nodes known it
  shut from 86-100 deg each time; with only the door's own (idle) node known it didn't. So the shut now looks through
  the door's controllers at once and every frame while it lasts, and keeps every node's count at 0 with nobody near
  until the door's pose reads shut (under 1 deg) or 90 frames pass.
- So: a half disc of 2 m on the door's -X side (where it swings to), drawn as **door close** (features/views/interactview.cpp). Not
  checked in game: walking out of it and timing the close.

## Security guards: how they see Link

*Both builds; 1.1.1 addresses, 1.0.0 in brackets; values checked in game 26th November 2026.*

- **Which actors:** the Gerudo fortress's (`Npc_Gerudo_GEN_SecurityGuard`, `Npc_Gerudo_FortressGuard`, its child) and
  `Npc_Hylia_Soldier_SecurityGuard`. Each has a `SecurityGuardParam` (`GameParameter/SecurityGuardParam/…`) and the
  `NpcSecurityGuard` AI. The getter `main+0x28F72D0` [0x28A4DA0] (actor) searches the actor's parameter table
  `[[actor+0x270]+0xA8]` (count `+0x30`, sorted entries `+0x38`, each `{u32 hash, …, +8 holder}`, the parameter at
  `holder+0x150`) for hash `0x6160B32A`, and **gives a shared default to any actor without one** (Kaepora and Navi
  came back as guards until features/views/guardview.cpp searched the table itself).
- **When a guard finds Link** (`_LocalModule_48bfd38fee41`, in its pack's AI): only while
  `QueryNpcSecurityGuardIsSecurityMode` is true: `main+0x2BF660` [0x2AFC60] (actor), a blackboard bool (hash
  `0xF2F955A4`). Then, if `AlertMode.UseCustomLOS` (the AINB's own blackboard names it):
  `NpcSecurityGuard.action.CheckLineOfSight` (AI.Global pack) with IsAlert true, else with IsAlert false, sets
  IsFoundPlayer; failing both, the close check below. Without UseCustomLOS (the castle soldiers): the engine's sight
  (perception sense 1) or the close check. In security mode the node `OneshotCustomPerceptionParam` switches the
  sight to the receiver's `CustomSightParam.SecurityGuard`: DiscoverAngle 90, DiscoverHorizontalRange 7.5,
  vertical ±7.5 (both guards' `PerceptionReceiverParam`).
- **CheckLineOfSight:** from the Head bone's world matrix (QueryModelGetBoneMatrix34f), the front
  `SelfSpecifiedBoneFrontDir` (a column of the head's rotation by `CustomLOSBaseZ`; Skl_Root's +Z while an AS hold
  event 102 sets IgnoreCustomLOSRotateTracking). `SelectorNpcSecurityGuardCheckCustomLOSDistance` (`main+0x2CF9D70`):
  Link's distance across (XZ) from the head under `range × HorizontalDistMag` (1), and his height between the head's
  + `R[1]·(below, dist, 0)` and `R[1]·(above, dist, 0)` (R the head's rotation: the band tilts with the head).
  Then the angle between the front and Link's look-at point (`QueryAIScheduleGetVectorDegree180`, compared as abs)
  under `QueryNpcSecurityGuardGetCustomLOSAngleInFront`; then three rays (to Link's position, look-at point and
  between) must not all be blocked.
- **The custom LOS's numbers**, `(actor, const bool *is_alert) -> float`: range `0x2CF9550` [0x2CA5790] (7.5 with no
  param), below `0x2CF9760` [0x2CA59A0] (-2), above `0x2CF9960` [0x2CA5BA0] (2), angle `0x2CF9B60` [0x2CA5DA0] (90).
  Each picks `CustomLOSAreaParam.PlayerRidingHorse` if the player is on a horse, else `Dark` if
  `QueryNpcSecurityGuardIsInDarkArea` (`0x2CF8DD0` [0x2CA5010]: the actor's blackboard IsInLightArea /
  IsInDarkArea), else `Light`, then its `Alert` or `Find` set. The Gerudo's file: Light find 14 m 45°, alert 24 m 45°,
  ±3.9 m; Dark alert 14.5 m 50° ±3 m (find has no range: the default); horse 8 / 16 m 75°. Read in game for a
  spawned `Npc_Gerudo_GEN_SecurityGuard` in Hyrule Field (daylight): 14 m 45°, 24 m 45°, -3.9..3.9, on both builds.
- **Which head axis:** `CustomLOSBaseX` and `CustomLOSBaseY` are MurmurHash3 enum names: `"Z"` and `"X"`. In game the
  head's +X column is up (its Y component 1.00) and its +Y column, flattened, matched the body's +Z (the actor's rows
  at `+0x328`) and pointed at Link, for both guards. So the front is the head's +Y.
- **The AlertMode object** (`main+0x28F73A0` [0x28A4E70] (param), inheriting from the parent param when unset): bools
  packed before the set flags: `UseCustomLOS` value `+0xFD`, flag `+0x114`; CloseToPlayer object `+0x58` (flag
  `+0xFF`) with ThresholdInDarkArea `+0x38`, InLightArea `+0x3C`, WhenPlayerRidingHorse `+0x40` (flags `+0x44..46`);
  CustomLOSAreaParam `+0x60` (flag `+0x115`) with Dark `+0x38`, Light `+0x40`, Horse `+0x48`, each with Alert `+0x38`
  and Find `+0x40` (HorizontalDistance `+0x3C`). Read in game: the Gerudo's `+0xFD` 1, the soldier's 0; both
  CloseToPlayer light 3.0 (the struct default for the soldier).
- **The close check** (`_LocalModule_6ee85ae20086`): any perceived enemy-affinity emitter within the CloseToPlayer
  threshold (light, dark or horse), not in cover.
- **The bone:** `main+0x1B3620` [0x7C6DA0] (model, `const char *const *name`) returns `{u16 part, u16 bone}` through
  x8; the model is the model component's (`[[actor+0x270]+8]`) vtable slot `0xF8`; the bone's world matrix (3 rows
  of 4) is `(**(parts[part]))->vtable[0x78/8](skeleton, out, bone)`, parts at `model+0x28`.
- **The guard's state:** its BSA component `[[actor+0x270]+0x188]`, brain verb `u32 +0x28` (QueryBSAGetBrainVerb, calc
  `main+0x29BB9E0` [0x2969540], same code). The BrainVerb enum's names are in main in order: 3 MoveTo, 5 Alerted,
  8 Lookout, 19 Patrol, 51 SuspiciousIindividualDiscovered (sic: caught), 54 SuspiciousIindividualNotice, 59
  VeryCloseNotice. Seen in the castle courtyard (26th November 2026): patrolling soldiers 19 and 8, the gate pair 3,
  and the one that caught Link 51 as its "Who's there?!" played.
- **The courtyard's child soldiers** (`Npc_Hylia_Soldier_021`, `023` to `027_Child`) have SecurityGuardParams of their own
  with custom sight: 12 m / 50° find, 20 m alert (021 and 024: find band -3..-1 m, i.e. lower than the head), 023 10 m
  / 15 m at 60°; the gate pair `Npc_Hylia_Soldier_010_Child` the standard sight. All were on duty.
- **Patrol paths:** a map layout's `Rails` named `Guide` (tools/rails.py -> data/rails.json): points with Translate, a
  Rotate (Y: the way the NPC faces there with IsAdjustPosAndDirToPoint) and WaitFrame / WaitASKeyName
  (Act_LookAround, 180 frames, for the courtyard). NpcCommon_Patrol's `ActionSeq_RailMoveToDefault` walks one, back
  and forth (IsOneWay false) or round a closed one. Which rail an actor walks is in the layout after all: the actor's
  own `Rails` list (`{Dst: the rail's Hash, Name/Gyaml "Reference"}`, besides its `Links`), in the same map's Static
  or Dynamic layout. 207 such links to Guide rails; 177 of the 182 rails have one: Gerudo guards, castle soldiers,
  townspeople (Zelda's 11, Dampé's), dogs, cuccos, rolling rocks, moving floors and spikes, Poes. The actor's
  layout Hash is the instance id the game keeps at `[[actor+0x3D8]+0x88]` (features/saves/memfile.cpp; to be confirmed against a rail
  owner with remote's `actor`). features/views/guardview.cpp draws a guard's nearby rails (within 4 m) as before, and any actor's own
  rails by that id (data_rail_owners) when its **path** switch is on.
- **What hides Link, drawn:** the module's ground cast (`main+0x5FF750`, layer 0x1A = 26) is the layer the
  CheckLineOfSight rays test for blockers (LayerHitMask 26). features/views/guardview.cpp casts 25 rays across a guard's widest sight
  from the head to Link's middle height over its feet (0.8 m), 75 a frame round the guards, and stops each sight there.
  In the courtyard they stopped at the hedges, crates and shelves.
- **Triangles:** gpuui draws a quad as a 4-vertex strip of the unit square (0,0), (1,0), (0,1), (1,1); drawing 3 of
  them is the triangle corner, corner + u, corner + v (gpuui_triangle). A fan of parallelograms left streaks where
  each overlapped the next.
- **Not known:** whether the engine's sight takes DiscoverAngle either way of the front or as the whole cone (it's
  stored as degrees and radians, `deg × π/180`, no halving): features/views/guardview.cpp draws the larger. Whether the Gerudo's alert
  set catches Link at once or first has her look (IsFindPlayerImmediate is set for both guards). Guards spawned in
  Hyrule Field are off duty there; the courtyard's were on duty.
- **Found by:** the guards' packs (gamefiles.py), the AINB graphs (the `ainb` package), node names to their vtables
  (getName at slot 19, the node's calc at 39) and the functions they call; 1.0.0's by masked signature, each unique.

## A spawned horse of one's own: the owned horse and the rodeo bit

*1.1.1 addresses, 1.0.0 in brackets.*

- **Why a spawned Epona won't be ridden:** a ridden horse whose **rodeo bit** is set bucks the rider off. It's bit 3
  of the u32 at QuadrupedComponent `+0x2E8`, QuadrupedComponent `[[actor+0x270]+0x388]` (`QueryQuadrupedCanRodeo`
  `0x2ACB9F0` [`0x2A789A0`], `OneShotQuadrupedChangeCanRodeo` `0x2916B00`). `Animal_Epona_Adult`'s QuadrupedParam has
  `CanRodeoDefault` true (`Animal_Horse`'s false). The component's init (`0x9784D8`) sets it from that and clears it
  for the owned horse (the actor's id `+0x18` equal to OwnedHorseMgr `+0x80` or `+0xB0`); the horse's setup clears it
  after the Lon Lon race (`Step_Get_Epona` == AfterWonGambleRace), and the rodeo clears it when it succeeds. A spawned
  Epona is none of these, so she bucks, adult Link included, on a save that has her or not.
- **Owned:** OwnedHorseMgr is `0xB3CC40` [`0x26AD4E0`] `(scene manager [main+scene_mgr_ptr])`; `0x329D990`
  [`0x323E840`] `(mgr, horse)` registers a horse as the owned one (what the map's horse setup and the horse component
  call; it does nothing unless the horse's kind is 1 or 2), after which `+0x80` is the horse's id. It doesn't touch
  the rodeo bit (the init ran before it), so quick spawn's **epona (owned)** registers her and clears the bit for 60
  frames (the init can set it again just after she appears).
- **Checked in game** (24th November 2026, 1.1.1): adult Link in Gerudo Fortress, on a save that never won Epona,
  mounts and rides her (registered alone, or with the Epona quest at Complete, she still bucked); child Link in Lon
  Lon Ranch mounts her too, slowly and with odd poses (his model has no horse animations). 1.0.0's addresses are
  masked-signature matches through the callers, not run. Not tried: whether Epona's Song then calls her (the save
  had no song).

## Twinrova's fight: two actors, then one, switched by the stage's Logic

*1.0.0 game files; strings only, not checked in game.*

- **Where it lives:** `TwinrovaStage` (`romfs/Banc/DreamWorld/TwinrovaStage_*.bcett.byml.zs`) places no boss actor. Its
  Logic root `romfs/Logic/TwinrovaStage_8656.logic.root.ainb` runs the prefab module
  `Enemy_DungeonBoss_Twinrova_Prefab_6165.logic.module.ainb`, which holds the actor instances
  `Enemy_KotakeKoumeBattleManager_27be`, `Enemy_DungeonBoss_Koume_a27a`, `Enemy_DungeonBoss_Kotake_db41` and
  `Enemy_DungeonBoss_Twinrova_ed76`, and creates or deletes them by layer: `Cerate_Boss_00` / `Delete_Boss_00` (the
  sisters), `Cerate_Boss_01` / `Delete_Boss_01` (Twinrova), `Create_WarpPrefab` (the blue warp afterwards).
- **GameData it reads and writes** (all unsaved, `s = -1`, so memfiles carry them as session fields):
  `DreamWorld_BossAppear` (r `0x09`), `Enemy_DungeonBoss_TwinrovaChange` (r `0x01`), `SpiritTemple_Boss_IsCombine` and
  `SpiritTemple_Boss_IsSplit` (r `0x09`), `SpiritTemple_Boss_CombineRetryCount` and `SpiritTemple_Boss_SplitRetryCount`
  (Int, r `0xA0`). The root reads them with `HoldGameDataGetBoolSimple`; the prefab writes them with
  `TriggerGameDataSetBoolTrue/False`. `IsBossBattle` (r `0x08`) is also unsaved.
- **Phase 1:** `Enemy_DungeonBoss_Kotake` and `Enemy_DungeonBoss_Koume` (separate actors) with
  `Enemy_KotakeKoumeBattleManager`, whose AI root is the native node `ExecuteKotakeKoumeBattleManagerAI`. The manager's
  blackboard (`BlackboardParamTable/Enemy_KotakeKoumeBattleManager`): S32 `SyncLife` (init 12, the shared life),
  F32 `MinDirRotAngle`, `MinRange`, `MaxRange`, Vec3 `RoomCenterPos`, `BattleTargetPos`, Bool `IsDebugDraw`. Its param
  `game__enemy__KotakeKoumeBattleManagerParam/Default`: `IntervalFrame` 480, `MinRange` 8, `MaxRange` 19,
  `ChangeAttackStateAngleDiff` 40, `IsKotakeFirstRotateLeft` true. It sets the Logic bools `IsEnableFireField` /
  `IsEnableIceField` (the prefab swaps the env palette `SpiritTemple_BossFire` / `SpiritTemple_BossIce` on them).
- **Phase 2:** the merged actor `Enemy_DungeonBoss_Twinrova` (its own pack). Its fight runs three action sequences,
  `Enemy_DungeonBoss_Twinrova_LandBattle`, `_LandBattle_Middle` and `_LandBattle_Climax`; the utility root and the
  Middle/Climax sequences pick by `QueryActorLife` (`RemainingPercent`) through `SelectorMathLessOrEqualF32`, so the
  sub-phase follows its life. Blackboard keys seen: `Twinrova_RoomCenterPos`, `Twinrova_AttackAnchorPos`,
  `Twinrova_FieldHeight`, `Twinrova_PrevElement`, `Twinrova_CurrentTargetPosIndex`, `Twinrova_PreTargetPosIndex`,
  `Twinrova_SameElementBulletContinuityNum`, `Twinrova_AttackChainedNum`, `Twinrova_IsTargetUnderField`,
  `Twinrova_IsEnabledMoveRushAttack`, `IsStartBattle`.
- **Boss AI graphs live inside the actor packs** (`romfs/Pack/Actor/Enemy_DungeonBoss_*.pack.zs`, `AI/*.ainb`), not in
  `romfs/AI/`; only Volvagia has a loose module there. The other bosses' Logic prefabs are in `romfs/Logic/`
  (`Enemy_DungeonBoss_<Name>_Prefab_*.logic.module.ainb`; Ganon also has `Enemy_DungeonBoss_Ganon_SecondHalfBattle`).
- **Not known yet:** whether the root creates `Boss_01` directly on boot when `Enemy_DungeonBoss_TwinrovaChange` /
  `SpiritTemple_Boss_IsCombine` are already set (the retry counters suggest a retry path), and what ResetGimmick does
  to the boss layers.
