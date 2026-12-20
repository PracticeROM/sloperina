# Link's position, physics and levitation

Where Link's position really lives, how the module moves and holds him, and how his collision is switched off.
[Collisions measured on Link's body](animals.md#cucco-teleport-the-holds-pull-havok-substeps-bounces-and-missed-contacts)
(substeps, bounces, missed contacts) are with the Cucco teleport they were measured on.

## Link's physics record

*1.0.0 and 1.1.1.*

- **Link's Havok physics record (`game/phive.cpp`, `features/link/levitate.cpp`):**
  - `phive_mgr_ptr`: `main+0x4C18258` (`1.0.0`), `main+0x4C7DF00` (`1.1.1`): the slot the void map reads too
    (the ground map hangs off the same manager, at `+0xC0` / `+0x170`).
  - From Link's controller body `cct_body = [[[[[[link_actor()+0x270]+0x50]+0x20]+0x10]+8]+0x20]`:
    - `world_idx = (*(u64 *)(cct_body + 0x70) >> 5) & 1`
    - `body_id = (u32)(*(u64 *)(*(uintptr_t *)(cct_body + 0x78) + 8))`, `body_idx = body_id & 0xFFFFFF`
    - `hknpWorld = [[[*(*(main+phive_mgr_ptr) + 0xC0) + 0xC8 + world_idx * 8] + 0xE0]`
    - `hknpBody = [hknpWorld + 0x48][body_idx / 42] + (body_idx % 42) * 0xC0` (`+0xB8 == cct_body`)
    - `motion_id = *(u32 *)(hknpBody + 0x80)` (`< *(u32 *)(hknpWorld + 0x798)`)
    - `hknpMotion = [hknpWorld + 0x708][motion_id >> 6] + (motion_id & 0x3F) * 0x80` (`*(u32 *)(hknpMotion + 0x60) == body_id`)
  - The physics record is `hknpMotion + 0x10` (position doubles followed by 48-byte motion state; `+0x50` is
    `hknpMotion + 0x60`/`+0x64`, which holds `body_id` above `0x5F7F3DCD`).
- **Physics record motion state** (after the position doubles, f32): `+0x24/+0x28/+0x2C` = requested velocity
  (z, x, y), `+0x3C/+0x40/+0x44` = the same after collision (a blocked component becomes 0); the actor's velocity at
  `+0x388` follows the second copy. The game ignores the position while this is all zero, hence `WAKE`.

## Copies of Link's position

- **A copy, not the record:** Link's actor `[+0x8]` → `[+0x458]` → `[+0x410]` → `+0x288` holds (x, y, z) doubles 0.585 above
  his drawn position, followed by a second (x, y, z) about 1 unit lower. A pointer search from the actor (depth 4)
  finds this and one more like it. **The game rewrites it from the real record every frame:** a per-frame trace
  of writing a rising y showed the game's value back each frame (wrote 115.338, read 115.062). Writing it does
  nothing lasting.
- **Crashes:** game.py's 48-byte WAKE written after one of these copies (over the second position) crashed the game,
  twice. So did test-writing loosely matched look-alikes (1.0 tolerance, 12 matches). Nothing is now written past a
  position unless the bytes there are all zero or plausible floats, and doubles there mark a copy.

## Moving Link from the menu

- `Game.teleport(x, y, z)` writes the physics record (`+ PHYS_Y`) followed by `WAKE` when the record is known,
  so it works while the game is paused: the record keeps what was written and the move shows when gameplay runs.
  `_record_ok` (record within 3 units of the drawn position) fails in between, so `_record_is_ours` also accepts
  a record that still holds our last write. While floating, the float loop takes the position (`_lev_jump`);
  during a soft landing the landing is ended first (its curve would pull him back).
- If the record isn't known yet, `move_link` finds it, which nudges Link and needs the game running.
- **The dive meter** isn't a save field (only "Diving depth", the scale) or one of the parameter objects on
  Link's status object (`[[link+8]+0x6A0]`: only health `+0x1C10` and max health `+0x1C18`, each listed twice,
  `+0x1CD8/+0x1CE0`). `tools/linkwatch.py` records his actor, status object and every object they point to
  (394 objects, 816 KiB) to find it from a dive.
- **What it isn't (so far):** `[link+0x6F8] +0x188..+0x194` follows the meter (0..1) but is a short history of
  gauge values for its animation, rewritten every frame (writing it does nothing). The ~4,100 objects two
  pointers out from Link hold 16 more 0..1 copies; holding each full during a dive didn't slow the meter. Code
  storing to +0x18C/+0x190/+0x194 together (`main+0x33ED40`, a 4x4 matrix normalise; `main+0x27BD5DC`, a
  vector copy) isn't it either. `tools/meterscan.py` now scans the whole heap (5.3 GiB) in batches while the
  meter drains, saving progress in `tools/meterscan_state.json`.

## Setting Link's rotation

*1.0.0; 1.1.1 in brackets.*

- **Character controller rotation setter:** In `vt_cct_property`, slot `+0x110` (`OneShotCctChangeRotation`, `1.0.0:
  main+0x65EE00`, `1.1.1: main+0x6B8910`) takes `(property, const float mat33[9])` in the same row-major 3x3 layout as
  actor `+0x328` (so yaw `(fx, fz)` is `{ fz, 0, fx, 0, 1, 0, -fx, 0, fz }`), paired with the position setter at slot
  `+0xE8`.

## Locking Link's X, Y and Z

- **Cause:** the game's collision resolver and its body-position stores move Link after the module writes him, so
  a written position doesn't hold through address writes. The stores are: collision `main+0x18D2C18`, `+0x18D2C20`; body `main+0x180EA24` (`stp d0, d1,
  [x23, #0x10]`, X and Y together) and `main+0x180EA2C` (`str d0, [x23, #0x20]`, Z). Link's body centre is the
  physics record (`features/link/levitate.cpp`), 0.585 above his drawn position.
- **Fix:** We replace each store with a branch to a stub in the cave (`STORES_OFF` = 0x80). The stub
  saves x16/x17 and tests bits in the lock word. X and Y share the stp, so its stub runs one of four variants
  `features/link/lock.cpp` sets the bits from the menu (link > lock X / lock Y / lock Z) 
  and from save / load position (all three, while a load settles). The menu's
  locks let go when the map changes, since a warp runs Link through the same stores.
- **Axes:** Y is height; X and Z are horizontal.
- **Checked:** `mkips` writes the stubs and branches for `1.1.1`; the words were compared with clang's assembly
  (`stp`/`ldp`, `adrp`/`ldr` of the slot, the `tbnz` bit numbers, the original stores) and every branch resolves to
  its intended address. The module files compile for aarch64.
- **1.0.0** (22nd November 2026): the same stores at `main+0x17C8D24` (X+Y), `+0x17C8D2C` (Z), `+0x188D3B8` and
  `+0x188D3C0` (collision), each matched on all 65 masked words round it in a memory dump; the lock word is
  `main+0x4E2A078`, after the hook slot as in 1.1.1 (MOD0's bss ends at `0x4E2A068`). Patch version 5.
- **Not verified in game on 1.0.0.**

## Levitate jerks Link about, can't steer, and once crashed the game

- **Symptom:** holding L3 shot Link upward and yanked him about; he couldn't be moved with the left stick; one
  session ended in a crash. The log showed two "moved Link with record" lines in the same instant, and about ten
  record searches within one second ending in "no record moved Link".
- **Cause 1 (jerks):** releasing and re-pressing L3 while the first press was still searching for Link's physics
  record started a second loop. Both loops checked the shared on/off flag, so both kept writing heights with
  different starting points.
- **Cause 2 (crash):** each overlapping press ran `move_link`'s search, which writes into candidate records. Writing
  look-alike records is what broke the camera and softlocked the game before (see "position" in `game.py`).
- **Cause 3 (no steering):** only the height was written. The game treats Link as falling, and falling Link has no
  air control.
- **Fix:** one loop at a time (`Game._lev_lock` plus a press number that older loops check); a failed search waits
  `LEV_FIND_RETRY` seconds before trying again; the loop writes x, y, z, with the rise easing in and horizontal
  speed set from the left stick relative to the camera (camera forward from `[[main+0x4E98068]+0x68]` +0x38/+0x44,
  right = (-fz, fx)). It stops moving Link when the game's frame counter stops (menu open, emulator paused). The
  controls are now tap L3 to float or drop, hold R3 to keep the height.
- **Found by:** the log; a live test measured each 0.1 s of movement against the camera's forward and right, plus a
  screenshot before and after a move to the right.

## Levitate floats Link through walls

- **Symptom:** steering while floating passed straight through walls and rocks.
- **Cause:** the game does resolve collisions for a position we write: between our writes it pushes Link back out
  of a wall. But the float wrote its own running x/z every millisecond, which undid each push-back.
- **Fix** (`Game._float`): each step starts from the game's current x/z when the game has moved Link *against* his
  heading (a push-back), and otherwise from our own position. A push-back marks the wall for `LEV_WALL_MEMORY`;
  while marked, the velocity into it is removed and moves towards it are refused. Push-backs only count once the
  heading has held for `LEV_STEADY_TIME` (0.1-0.2 s). The height stays ours. Settings > "levitate through
  walls" (`levitate_through_walls`, `Game.lev_through_walls`) skips all of this, which is the old behaviour.
- **Why each part is needed:**
  - Starting every step from the game's position also takes in the game's own momentum (it turns our moves into
    velocity at actor `+0x3A0/+0x3A8`): after the stick was let go, Link slid on 2.5 units.
  - Without the wall mark, Link crept about a unit into the rock (hidden inside it). The game's leftover momentum
    into the wall also counted as a push-back once he turned to back off, so he got stuck.
  - Without the steady-heading check, the momentum from the old direction counted as a push-back for about 0.25 s
    after every turn.
- **Found by:** a hover-and-push test into a known rock wall in SacredForestMeadow_Child, from (-5.94, 115.86,
  -106.58) along (0.978, -0.209). The wall is about 10.1 units away. Pushing down into the floor showed the same
  push-back (Link sank about 0.4 and held). Result: Link holds at 9.9-10.1 against the wall through 2.5 s at full
  speed, backs off normally, stops within 0.26 units of the stick being released, and reverses in about 0.25 s
  (that's the ease-in).
- **Push-out:** while Link floated against air wall A
  ([Air walls](collision-and-combat.md#air-walls-where-they-are-and-what-they-do)), the requested velocity (record `+0x24`) jumped to +79 to +85 units/s
  out of the wall, and Link left at about 47 units/s, losing it only slowly in the air (wallwatch, `tools/wallwatch.py`).
  It looks like penetration depth over one frame, so the deeper he is when the game resolves it, the harder the
  launch. Which face it chooses hasn't been measured cleanly yet (the overlay's writes were mixed in).

## Levitate didn't lift Link off the ground (Lost Woods)

- **Symptom:** L3 started the float (no errors) but Link stayed on the ground.
- **Cause 1:** the frozen-gameplay check ([Air walls](collision-and-combat.md#air-walls-where-they-are-and-what-they-do)) only watched the record. Standing, the game snaps Link to the
  ground without touching the record (his drawn height flickers), so after the first small lift the float
  decided gameplay was frozen and stopped rising.
- **Cause 2:** standing, the game also clears the motion state after the position (`WAKE`) and then ignores the
  record altogether. `WAKE` was written once at the start; in the meadow Link was airborne before it was cleared,
  in the Lost Woods it wasn't.
- **Fix:** gameplay counts as running if either the record or the drawn position changed; the first
  `LEV_START_GRACE` (0.3 s) never counts as frozen; the float rewrites `WAKE` whenever it finds it cleared.
  Tested in LostWood_Child: about 2.4 units in 1.2 s, then a normal landing.
- **The frame counter (`main+0x4E84BA0`) keeps running in the game's menus** (pause screen, R item menu) while
  gameplay is frozen. The levitate used it to hold still while paused, so in the R menu it kept moving Link with no
  collision, which caused most of the launches and the "lost Link's record" stops. It now holds still when the game
  hasn't touched Link's record for `LEV_PAUSED_AFTER` (every gameplay frame moves him off what we wrote).

## Loading zones don't fire while Link's collision is off

- **Symptom:** floating into a loading zone with levitate's **through walls** on did nothing; the exit fired as
  soon as levitate was turned off (log: collision bypass off, then `exit taken to GanonCastle` 0.8 s later).
- **Cause:** the bypass is the game's ForceNoHit mode on Link's controller bodies (game/phive.cpp), which also stops the
  zone's trigger (an `Area` actor's rigid body sensor) from seeing him.
- **Fix:** `tools/exits.py` builds `data/exits.json` from the map layouts: an `AiGroups` entry whose `Logic` is
  `FieldDungeonEntranceSet` references the exit (`FieldAndDungeonEntranceEventRequestActor`, destination in
  `NextBancParamName{Child,Adult}`) and its `Area`, a unit box (-0.5..0.5 across, 0..1 up) placed like an air wall
  (151 zones in 49 maps, all boxes). features/link/levitate.cpp ends levitation (and walk through walls hands collision back) while
  Link's middle is within 0.5 of one, and refuses L3 there. Doors entered with A aren't in this list.

## Switching Link's collision off: ForceNoHit

*0.0.9 test build.*

- **Symptom confirmed by the user in 0.0.8:** some walls pass, others block Link or trap him.
  The session log shows the record returning to y=110.463 while the mod requests heights from
  108.701 to 112.102, and drawn y remains 109.623. `frozen` remains zero in those attempts.
  The pause heuristic therefore does not explain this particular blockage. Disabling only the
  mod's push-back response never disabled the game's collision solver.
- **Verified by disassembly and read-only live inspection:** the character property resolves as
  `[ [ [ [ [link_actor()+0x270]+0x50]+0x20]+0x10]+8 ]`, each bracket a u64 dereference.
  Its vtable is main+0x4C34F10 (`CharacterProperty`); +0x20 points to the controller body,
  vtable main+0x4C34658. These are module offsets, not session addresses.
- `OneShotPhysicsCctChangePosition` at main+0x2900120 follows this chain and calls property
  vtable +0xE8 = main+0x6B2530 with a pointer to three f32 coordinates. This preserves the
  rotation, changes the transform translation, then invokes the attached-body updates through
  vtable +0x250 = main+0x6B23A0. The controller transform translation and Link's drawn position
  matched in live reads. The scanned double record uses the capsule centre; the mod measures
  its vertical offset from drawn feet when floating starts rather than assuming child/adult height.
- `OneshotChangeForceNoHitMode` (name getter main+0x295F800, executor main+0x295F0D0) reaches
  that same body through property +0x20 at main+0x295F564..574. Its collision toggle calls
  main+0x158D40(body, bool). That function locks the body and queues the filter change. The
  current state is body +0x70 bit 11, overridden by `[body+0x60]+0xF8` bit 0 when that pending
  object's +0x100 bit 19 is set. The setter preserves the other filter fields.
- **Implementation:** `game/phive.cpp` validates the current actor/controller types, attached lists and
  pending state; remembers the prior collision mode; calls ForceNoHit while through-walls
  levitation is active; and uses the game's position setter alongside the existing physics
  record. L3, disable and mode changes restore the prior collision state. Unavailable objects
  defer restoration until they can be validated; replaced actors/controllers are never written.
  The frozen-state shortcut can no longer bypass the physics record's mapping check.
- **Validation boundary:** native build and host lifecycle/integration tests pass. Live reads
  verified the chain/types and static analysis verified the call paths. The emulator build ID matches the installed test module. With the option enabled, a live
  read confirms body +0x70 bit 11 becomes set and the controller transform matches drawn position.
  The user subsequently confirmed traversal through the previously blocking wall. The first retest had
  through-walls off (log and saved setting both confirmed), so it did not exercise the bypass. The release fall fix is documented below. Camera behavior
  is not separately verified. The old stationary-position pause heuristic remains.
- Walk through walls (cheats > player): when the stick holds Link against a wall for 0.2 s, the cheat switches off
  his controller's collision with the game's ForceNoHit (`game/phive.cpp`, "Native collision bypass") and walks him on at the
  height he was at through the controller's position setter, until the stick is let go or turned; then collision
  comes back and the landing is protected as after a float. Being retested in game with this method. Earlier tries,
  SacredForestMeadow_Child, a rock wall at about (8.56, 119.94, -105.41) in the physics record:
  - Writing Link's x/z each frame doesn't get him through: the game puts the record back at the wall every frame.
    Against a wall his requested velocity (record `+0x24`) drops from about 4.4 units/s at a run to 0.1-0.5.
  - Clearing the Player bits in Phive's layer table (PhiveConfig `LayerEntityFilterTable`, read at boot by
    `main+0xca326c` into two arrays of 22 u64 masks, 4 copies on the heap) did let him through, while it held his
    height: the game reads that table at run time. It changed every Player-layer body and needed a 21 s heap search
    (later spread over frames), so the cheat moved to the controller's own ForceNoHit (0.0.9's levitate method).

## Levitation: notes by release

- **Manual vertical controls (fork 0.0.8):** X commands ascent, B commands descent, neither/both
  hold height; R3 overrides both. At a legacy saved speed of 0, manual movement uses 4 units/s.
  With through-walls enabled, B descent bypasses the mod's upward floor correction, which would
  otherwise undo downward movement every frame. X/B/R3 are masked from the game only while floating.
  Host tests verify direction/release/reversal, floor feedback, simultaneous horizontal movement,
  menus, legacy zero speed and mask cleanup. This is not a collision-mask change: wall/ceiling
  blocking, camera follow and the stationary-position pause heuristic remain unresolved. No game
  runtime verification of the controls has been performed.
- **Zero-rise hover (fork 0.0.6):** rise speed previously offered a minimum of 2, and settings
  rejected 0. The menu now offers 0 and settings retain it. At zero rise, vertical levitation velocity
  is explicitly cleared: simply adding 0 to the options would leave a previous upward velocity
  unchanged because the acceleration step is also 0. Host tests verify stationary hover without R3,
  horizontal wall passage at fixed height, switching from positive rise to 0 and back, and persistence.
  Floor corrections from 0.0.5 still apply; the game's runtime behavior remains to be tested.
- **Levitation floor support (fork 0.0.5):** `float_step` read the game's current y but then wrote
  its own accumulated y back, discarding upward physics corrections even while passing through walls.
  It now retains the higher of those heights before adding the requested rise. Horizontal wall
  push-back remains controlled by the existing option; downward drift does not lower the hover.
  Host tests exercise floor corrections, rising platforms, both wall modes, pause/drop and record loss.
  This is not a floor raycast or a change to collision masks: an upward change can also be an impulse,
  and missing geometry or a floor crossed between physics updates cannot be detected here. Actual
  wall/floor behavior, slopes and moving platforms still need in-game verification.

## JS Height: reset and lock

- **JS Height reset/lock (0.0.3):** the user supplied the f32 chain
  `[[link_actor() + 0x270] + 0x358] + 0x18E8` and reported `FLT_MAX` on fresh load, with jumps/sidehops
  replacing it with takeoff Y + 0.70. The watch reads it dynamically; optional reset writes `FLT_MAX`
  once and lock repeats that write in `WatchesFeature::on_frame`. Both resolve the current actor and check
  alignment, overflow and read/write mapping before writing only four bytes. Lock is session-only,
  defaults off, and continues independently of HUD visibility. Its interaction with the game's
  threshold setter/check ordering has not been runtime-verified. A per-frame freeze cannot guarantee
  suppression of a setter and check that run between mod frames; the game's setter would need separate
  investigation if that occurs.

## Releasing a float: the controller's velocity and the fall history

*0.0.9-test2.*

- Read-only observation of the running 0.0.9-test build found body `+0xE0` velocity
  `(0, -60, 0)` while Link hovered; actor output `+0x388` and momentum `+0x3A0`
  also reported approximately -60 Y. Clearing only scanned-record `+0x2C/+0x44`
  in 0.0.7/0.0.8 did not reset the actual controller (confirmed by the user).
- `ExecutePhysicsCctReduceVerticalGravityPositionVelocity`, helper main+0x278AA90,
  reads body+0xE0 and calls main+0x12DBE0 with a new vector. This setter locks the
  body and queues linear velocity at pending+0x3C with pending+0x100 bit 7. The
  mod now calls it each floating frame and once at release, preserving applied
  X/Z and clearing Y. Collision restoration follows the release reset. Gravity
  is not altered and velocity is not clamped during the subsequent fall.
- `QueryPhysicsCctIsOnGround` at main+0x2AABA20 reads property+0x48, selects the
  result pointer at +0x40 + 8*[+0x58], and tests result+0x10 == 0. This is used
  to end landing protection after six supported frames, rather than a timer.
- main+0x5FCF6C computes player+0x190C = player+0x18D4 - actor+0x320; +0x5FD128
  maintains the peak Y at player+0x18E0. +0x5FD19C feeds actor's base component
  `[[actor+0x270]+0x2B8]` at +0x1898. main+0x484A10 computes its fall distance
  +0x189C = max(origin Y - actor Y, 0). During levitation and its first landing,
  these origins follow current Y and distances are cleared. The base backpointer
  +0x1340 and player backpointer +0x18 must match the current actor before writes.
  JS Height +0x18E8, health, gravity and actual position are untouched by this reset.
- The old 90-frame health refund was removed. It could expire during a long drop
  and restored damage after it happened. The new mechanism resets fall history;
  it does not suppress enemies or other damage and does not provide void immunity.
- Host tests pass for terminal-speed reset, preserving horizontal motion, null/
  unavailable/replaced objects, exact fall-history targets, long drops, supported
  landing, and ending protection. Native v131072 build passes without warnings.
  **User runtime result: gentle fall, no damage.** The test2 log independently
  shows the release reset queued, collision restored, and normal fall damage restored after
  landing. This is a confirmed test case, not exhaustive coverage of every scene/event.
- User confirmed the preceding test's native through-walls bypass passes the wall
  that previously trapped Link, after turning through walls ON.

## What didn't work

- Link's velocity on the actor (`+0x388/+0x38C/+0x390`): output only. Writing `+0x38C` (y) every millisecond while
  he stood still kept the value but didn't move him, and the game set it back to 0 afterwards ([Levitate jerks Link about, can't steer, and once crashed the game](#levitate-jerks-link-about-cant-steer-and-once-crashed-the-game)).
- Steering by writing velocity instead of position ([Levitate floats Link through walls](#levitate-floats-link-through-walls)), tested while hovering at 4 units/s for 1 s each:
  - Record `+0x24/+0x28` (requested velocity) and actor `+0x388/+0x390`: no movement.
  - Record `+0x3C/+0x40` (after collision): moves Link only about 25% of the asked amount (the game rewrites it
    every frame), and it comes after collision, so it can't respect walls anyway.
- Zeroing actor `+0x3A0/+0x3A8` (the game's horizontal momentum) every ms while steering: Link went straight
  through the wall. The push-back is carried by that velocity.
