# Animals that drown, and carried Cuccos

The drowning modules of cuccos, dogs and horses, what restoring one takes, and what carrying a drowning Cucco does to
Link.

## Animals that drown and come back: their timers and where they come back

*1.1.1; checked in game, 27th November 2026; 1.0.0's vtables found by their names, not run.*

- **Who:** every actor pack was searched for a drowning module. Cuccos (all `Animal_Cucco*`) run
  `Kokko.action.interruptdrown.module` (AI.Global), dogs (`Animal_Dog_*`) `Animal_Dog.action.InterruptDrown.module`,
  horses (`Animal_Horse`, `Animal_Horse_For_Ingo`, `Animal_Epona_Child`, `Animal_Epona_Adult`)
  `Animal_Horse.action.interruptdrown.module`, which runs `HorseReturnToSafePositionWithEvent.module`. Their
  InterruptSeqParam has `IsDrownWhenInWater`, `DrownWaterDepth` 0.3 m for a cucco, 1.6 m for a dog or horse. Enemies
  with `IsDrownWhenInWater` drown and die: they don't come back.
- **Where the module runs:** the BSA action controller, `[[[comps+0x188]+0x1B0]+0x80]` (vtable `main+0x4B479E8`,
  `+0x1F0` the actor) for a cucco and Epona, not the AIComponent (`comps+0x48` is 0 for a cucco). It lists its
  definitions (count `+0x168`, array `+0x170`; the file at a definition's `+0x10`, its name the file's first string:
  `[file+0x24]` is the string pool, the name at its offset 0). Its units (count `+0x18`, array `+0x20`, 0x18 each)
  go with them one for one: a unit's `+0x10` is its definition. A module's nodes are made just after its unit
  (`[node+8]` the unit, the node's index in its file a u16 at `+0x1C`), as with the doors ([When a swinging door closes behind Link](actors.md#when-a-swinging-door-closes-behind-link)).
- **The counters:** `SelectorGenericFrameCounter` (vtable `0x4AFD250` [1.0.0 `0x4A98280`], calc slot 39
  `main+0x9A76D0`) adds the frame step to `+0x20` and finishes at the f32 its `+0x50` points to (low bits flags);
  `ExecuteGenericCounter` (vtable `0x499F200` [`0x493A8D8`], update slot 30 `main+0x5EEAA0`) counts `+0x20` down
  through `main+0x5ED3D0` (the doors' countdown) from its length at `+0x2C`. They count the game's own time: a horse's
  goes down about 2.2 a frame (frame advance, Lake Hylia), a cucco's about 1 (its AI runs every other frame). They
  keep their last values once done.
- **A cucco** in water deeper than 0.3 m: node 35 (30) in the water, 125 (up to 120) turning to the land it means
  to jump for, then up to `DrownJumpCountMax` (3) jumps (node 77 up to 600 each till it lands, 119 its 10 in the
  air); landed on the ground, it's out. Still in the water, node 14 (60) as it sinks and fades out, then it's put
  back and fades in (18, 10) and lands (31, 60). Seen in Zora's River: in the water 30, looking for land, one jump to
  the bank; and spawned in the river, sinking 60, put back, again and again.
- **Where a cucco comes back:** its blackboard Vec3f `WarpPos` (the actor blackboard `[[comps+0]+0x10]`: Vec3f count
  `+0x200`, names `+0x208`, values `+0x218`, 12 bytes each). `Kokko.utility.root` keeps it equal to `LandingPos`, the
  last place it landed on safely (it follows Link while he carries it). The drown module puts it on the navmesh
  within 2 m of WarpPos (raised 1 m) and drops it from above; with no WarpPos, at its home (`OneShotWarpToHomeMatrix`,
  or 10 m over it to fall). Seen: it came back at WarpPos's x and z exactly, dropping from 7 m up.
- **The home position** (`QueryActorGetHomePosition`, `main+0x29A6030` [`0x2953BE0`]): `actor+0x2EC`, unless
  `actor+0x519` bit 1, then `[[[comps+0x50]+0x20]+0x180]+0x10`. A dog comes back there, 60 frames (node 3) after it
  starts drowning.
- **A horse:** `HorseReturnToSafePositionWithEvent`: node 17 (`WaitFrameBeforeFadeOut`: AnimFrameForFadeOut 340 -
  FadeOutFrame 30 = 310) struggling, 18 (30) fading out, 19 (30) unseen, then it's put on its last landing if
  `QueryHorseCheckIfSafePosition` says it's safe, else `ExecuteHorseFindSafePos` looks within 200 m; then 14 (30)
  fading in. Its last landing (`QueryRidableGetLastLandingMtx`, `main+0x2AD1870`): the ridable `[comps+0x3A0]`,
  `[ridable+0x78]` whose slot 4 (`main+0x302E340`: `add x0, x0, #0xc; ret`) gives a 3 by 4 matrix at `+0xC`
  (translation `+0x18`, `+0x28`, `+0x38`); NaN in its first word while it has none. The same offsets in 1.0.0
  (`0x994AA0`, `0x2E41F10`). Seen: Epona spawned in Lake Hylia counted 358 down to 0, vanished and came back on her
  landing (the lake bed, 125.6 m), floated up and drowned again.
- **The fade out** (`OneShotStartModelAlphaFadeOut`, vtable `0x4A3ECF8` [`0x49DA280`], calc `main+0x294F290`
  [`0x28FCF40`]): on the model component `[comps+0x260]` (getter `main+0xC71C20` [`0xA7F650`]) it sets the step,
  `1 / FadeFrame`, at `+0x11C` and bits `0xC0` of `+0x128`. Read every frame through Epona's: the step went from
  0.167 to 0.033 (1/30, FadeOutFrame) as her count 17 ended, and back 14 frames later, as count 18 (30 counts) ended
  and she was hidden: the fade goes in the same counts as the counters (`+0x118` stayed 1.000: not the alpha). A
  cucco's FadeFrame is 6 (node 11), the start of its 60 of sinking. A dog's module has no fade.
- **What can't be done while it drowns:** `OneShotAttentionSenderChangeClientValid` (`main+0x88B4B0`, vtable
  `0x49F1968`) on the attention sender `[comps+0x160]`: a byte per DoActionType at `+0x3C` (a bit per who switched
  it off; 0 on), and the sender's clients of that type (count `+0x90`, array `+0x98`, 0x90 each, the type at `+0x34`)
  get bit 0 of their `+0x20` cleared. DoActionType: None, Talk, Awake, Lift (3), OpenDoor (4), OpenShutter,
  OpenTreasureBox, PickUp, Take, Sleep, Check, Buy, Ride (12), PullOut, Crawl, Grab, BringAlong, UseBeansHole, Catch,
  PutIn, OpenForEvent, Rematch, Touch, GrabSword, OpenChainLock, BlueFireTarget, FatalBlow, BlueFishTarget,
  DiggingHoleTour (28; main's names at `0x3EEDC90`). The cucco's drown module switches Lift off on entering and on
  again leaving; seen: `+0x3F` 1 all through a cucco's drowning in Lake Hylia (Talk and Check off too: it has
  neither). features/views/interactview.cpp leaves out a client whose action is off.
- So (features/views/drownview.cpp): the actor browser's **drown timer watches** read these counters (the one changing is the step it's
  at; what's left divided by how much it changes a frame): **drown timer** until the fade starts, **fade timer**,
  **respawn in** until it's put back. **respawn point** draws WarpPos, home or the last landing.

## Cucco drowning: the modules' internals, and the model's alpha fade

*1.1.1; 1.0.0 in brackets; disassembly verified.*

- **Actor Blackboard vs AIComponent Blackboard & Cucco `InterruptStruggle`:**
  - BSA-only actors (Cuccos, Epona) have `comps+0x48 == NULL`; their Actor Blackboard is `[[comps+0x00]+0x10]` with the
    same typed table layout (`S32` `0x0A8/0x0B0`, `F32` `0x120/0x128`, `Bool` `0x198/0x1A0`, `Vec3f` `0x210/0x218`,
    `U32` `0x558/0x560`; name count/ptr at `count_off - 0x10` / `-0x08`).
  - `Kokko.action.interruptstruggle.module` runs while Link holds a Cucco (`QueryLiftableIsBindState`) and updates
    Actor Blackboard `WarpPos`, `LandingPos`, and `IsSafeLandedFromDrown` from `QueryLiftableGetLifterLandingInfo`
    whenever Link is on safe ground.
- **Cucco `InterruptDrown` unit internals & `ModelComponent` alpha fade:**
  - `AIControllerUnit`: `unit+0x20` (`Blackboard*`) module-local blackboard (`BlackboardType = 0`, verified in
    `ExecuteBlackboardSetS32::calc_` `main+0x2642e94`); `unit+0x60` (`u32`) node count, `unit+0x68` (`Node**`) array
    indexed by node index; `unit+0x80` (`u32`) bit count, `unit+0x88` (`u32*`) **left-node** bitmap (inverted: slot 7
    enter `main+0x37ABB30` [`0x3749DB0`] clears bit `idx`; slot 9 leave `main+0x37ABB80` [`0x3749E90`] sets bit `idx`).
  - `SelectorGenericFrameCounter::calc_` (`main+0x9A76D0`): active while `(unit+0x88 bit idx == 0)`, `(node+0x18 & 2)`,
    and `*(u8*)(node+0x1E) == *(u8*)(node+0x58)`, adding frame step to `*(float*)(node+0x20)`.
  - `Kokko.action.interruptdrown.module` keeps `LandingWaterCount` (S32, jump count `0..3`) and `IsForceWarp` (Bool) in
    the unit's local blackboard `[unit+0x20]`. On `Enter` (node `7`), node `122` sets `IsForceWarp = !IsSafeLandedFromDrown`
    and node `124` clears `IsSafeLandedFromDrown` (Actor Blackboard); node `123` jumps straight to fade-out (`11`) +
    `kCuccoNodeSink` (`14`) when `IsForceWarp` is true. Restoring an early drown stage (`35`/`125`/`77`) therefore requires
    setting `IsSafeLandedFromDrown = 1` before requesting `InterruptDrown`.
  - **Cucco `InterruptSeq` (`Kokko.interruptseq.root`) and why `InterruptDrown` locks out `InterruptStruggle`:**
    - `BSAComponent::update` (`main+0xC1D20` [`0x95640`]) ticks the `InterruptMgr` subobject at `bsa+0x3018`
      (`main+0xC2AE0` [`0x96080`]), which resolves `InterruptSeq` at **`[[[bsa + 0x3CD0]] + 0x18]`** (`+0xCB8` inside
      `bsa+0x3018`, `1.1.1 0xC2B28`, `1.0.0 0x960C8`) and calls `AIController::update(wrapper, dt0, dt1)`
      (`main+0xBF9C0` / `0xC2090` [`0x94130`]) with `dt0/dt1` from `bsa+0x38/+0x3C`. By contrast, the BSA controller
      array at `[bsa+0x1B0]` (`count` at `+0x00`, `elems` at `+0x08`, `wrapper` at `[elems[i]+0x18]`) only holds
      `elems[0]` = `action.root`, `elems[2]` = `sp.action.root`, `elems[5]` = `brain.root`, `elems[6]` = `utility.root`,
      and `elems[7]` = `utility.nocalcskip.root` — it does **not** contain `InterruptSeq`. Each `wrapper` holds a
      pointer to its root unit at `[wrapper+0x20]` (`[[wrapper+0x20]] -> +0x10 def -> +0x10 AIB file`, verified in
      `0xD3E28`; e.g. `Animal_Cucco_FallLiftedCuccoWhenInArea.interruptseq.root` on `Animal_Cucco_CatchCucco`).
    - Inside `Kokko.interruptseq.root` (and `Animal_Cucco_FallLiftedCuccoWhenInArea.interruptseq.root`), node `7`
      (`SelectorBSAKokkoInterruptAction`, vtable `main+0x4AFA800`, update `0x747460`) calls `checkInterruptAction`
      (`0x748460`) -> `selectInterruptVerb` (`0x3F5360`).
    - `selectInterruptVerb` checks `bsa+0x4B0 + cur_verb*16 + 9` bit 3 (forbid interrupt), then calls
      `checkDrownInterrupt` (`main+0xAD9C34` [`0xAFE420`]) which tests water contact via
      `[[[[[actor+0x270]+0x50]+0x20]+0x10]+0x08]+0x38` (`+0x1D0` u16 bit 0, `+0x190` u8 bit 0, `+0x120` float depth;
      or non-CCT fallback `[[[p20+0x190]+0x210]]` `+0x78 > 0` and `+0x38 - [body+0x9C] > threshold`). When true, it
      returns verb `0x9D` (157) with `*outRestart = 1`, forcing `SelectorBSAKokkoInterruptAction` into `YesInterrupt`
      (node `9` -> `11` -> `ExecuteBSASetInterruptActionVerb`), which calls `BSAComponent::setActionVerb` (`flags = 0x101`)
      on enter and refreshes `slot0` (`flags = 0`) every frame while `InterruptDrown` is busy.
    - When `cur_verb == 0x9D` (`0x3F5418: cmp w28, #157; b.eq return 0`), `selectInterruptVerb` returns `0`, so
      `SelectorBSAKokkoInterruptAction` keeps its active `YesInterrupt(0x9D)` child running and **never switches to
      `InterruptStruggle` (`0x9E`)** even while Link holds the Cucco — this is why picking up a Cucco on its first
      drowning frame freezes `WarpPos` until drowning completes.
    - Conversely, calling `BSAComponent::setActionVerb(bsa, 0x9D, ...)` directly without putting `InterruptSeq` into
      `YesInterrupt(0x9D)` leaves `InterruptSeq` in `NoInterrupt` while `[bsa+0x3CE8] == 1` skips `ActionSeq`; on the
      next frame nobody refreshes `slot0`, so `BSAComponent` falls back to `Wait` (`0x28`) and then re-enters
      `InterruptStruggle` (`0x9E`). Temporarily arming `WaterContactInfo` (and clearing `vflag` bit 3 if set), ticking
      `AIController::update([[[bsa + 0x3CD0]] + 0x18], dt0, dt1)` once, and immediately restoring `WaterContactInfo`
      enters `InterruptDrown` cleanly (`via=1`, confirmed live on 1.1.1: `cur_verb` switches to `0x9D` on `+1f`
      and stays locked out of `InterruptStruggle` with `WarpPos` frozen while Link runs outside).
    - **Frozen `WaterContactInfo` while held out of water:** picking up a drowning Cucco freezes its CCT water contact
      update, so `WaterContactInfo` retains its pre-pickup values (`+0x1D0 = 1`, `+0x190 = 1`, `depth > 0.3`) until the
      Cucco is dropped or exits the area. After `LOOK` (`125`) ends, `JUMP` (`77`) checks `WaterContactInfo` after the
      10-frame air timer (`119`): with `WaterContactInfo` still marked in water, each jump ends in `11.0` counts and
      steps cleanly through jumps `1 -> 2 -> 3 -> SINK (14)` in ~2 s; without `WaterContactInfo` restored, jump 1 never
      sees water contact and stalls at `1 of 3` until the 600-count failsafe times out. `features/saves/memfile.cpp` now saves and
      restores `WaterContactInfo` (`+0x1D0`, `+0x190`, `+0x120`) under `kCuccoFWater`.
  - `ModelComponent` (`[comps+0x260]`) alpha fade update (`main+0x2E1EB10` [`0x2DCA4xx`]; identical offsets in 1.0.0):
    `+0x80` current alpha (`0..1`), `+0x84` previous alpha, `+0x11C` step (`1/FadeFrame`: `1/60` = `0.0167` during
    `kCuccoNodeSink` fade-out, `1/10` = `0.1000` during `kCuccoNodeFadeIn` fade-in, default `1/6`), `+0x120`
    dirty flags (`0x2500` refreshes renderer), `+0x128` fade flags (bit 2 fade-in `0xe000c7`, bit 3 fade-out `0xe000cb`,
    bits 6–7 sync `+0x84`, bit 14 hide at 0), `+0x134` (`u8`) fade-out active, `[[comps+0x10]+0xB0]` (`u8`: bit 2 normal
    visible, bit 4 hidden, bit 5 fade done). When a Cucco finishes node `14` (`60.0`) while still held (`liftable+0x2C
    == 3`), it warps above `WarpPos` and enters node `18` (`CUCCO_NODE_FADE_IN`) without unbinding, pulling Link with it.

## Cucco teleport: the hold's pull, Havok substeps, bounces and missed contacts

*1.1.1; measured over the GDB stub and with the teleport trail, 29th November–1st December 2026.*

Carrying a drowning Cucco ([Animals that drown and come back](#animals-that-drown-and-come-back-their-timers-and-where-they-come-back)) until the drown ends teleports it to its return point while Link still holds it, and
the hold drags Link after it for a few frames at hundreds of units/s. Compass: north is −z, east is +x.

**Timing caveat:** runs before 1st December were made in Lichii with its built-in "FPS Unlock" patch (with "Dynamic FPS",
applied to 1.1.1 automatically, listed under the game's add-ons), which makes the physics step follow the frame time.
The timing below is from the unmodified game only; the contact and collision results don't depend on it.

- **The return point** is the Cucco's frozen `WarpPos` ([Animals that drown and come back](#animals-that-drown-and-come-back-their-timers-and-where-they-come-back)). The teleport (`forceSetPosAndRot` `main+0x4C6630`,
  called from `main+0x4C8368`; never on Link) keeps its x and z but raises y: +11.0 under open sky or an actor roof (the
  windmill), less under static collision (+3.5 to +8.6 seen). Inferred: about 10 m plus [Animals that drown and come back](#animals-that-drown-and-come-back-their-timers-and-where-they-come-back)'s 1 m, stopped by static
  collision only.
- **The pull** comes from the physics solver through the hold (`LiftableConstraint`, string `main+0x3CC1813`, made in
  the lifter setup `main+0x2E48B60`, stored at `lifter+0x1A8`). Link's velocity callback (`blr` at `main+0x180E7BC`, to
  the virtual `main+0x18D2C40`) passes it through unchanged.
  - **Aim:** in open air, a point near the raised return point; for the windmill doorway target (−6.81, 106.21, 43.76)
    it was (+1.2, −1.15, +0.6) from it (one target only, so whether the offset is fixed is unknown).
  - **No momentum:** each frame's pull is aimed afresh from where Link is; his previous velocity isn't kept.
  - **Unmodified game:** the physics step is a **fixed 1/60 s per frame** (each frame's substeps add up to 0.0167 s while
    the game showed about 30 fps, so below 60 fps everything moves in slow motion). The first frame's pull was 28 × the
    gap to the aim point per second, so **frame 1 covers 47% of the gap** (two runs); frame 2 asked for more (about 72%).
  - **Ends** after 3–8 frames, fading on the last ones (2–4 units/s at 17 m); what ends it is open (not
    `FallLiftedCuccoArea`). At the release (`lifter+0x2B0` → 0, the Cucco's liftable `+0x2C` 3 → 7, `lifter+0x264` = 4)
    Link's velocity is zeroed, except that a release at rest gives a push of −1.70 down plus 1–3.5 units/s in a direction
    that doesn't follow his facing (maybe stick input).
- **The physics record:** Link's `hknpMotion` (game/phive.cpp `cct_motion_record() - 0x10`): position doubles at `+0x10`, the
  linear velocity at `+0x4C` (stored z, x, y; `+0x40` is the angular velocity, 0 for a character). The character
  integrator (`main+0x18DE120`) does `pos += v × dt` per substep and stores the new position at `main+0x18DF5EC`
  (`stp d4, d3, [x26, #0x10]`, x26 the motion; 1.0.0 `main+0x1899D8C`), which sloperinaGZ's teleport trail hooks. The
  velocity the frame asked for (`+0x34`, [Levitate floats Link through walls](link-physics.md#levitate-floats-link-through-walls)) is already cleared there.
- **Substeps (continuous collision):** a frame's step is split at every contact; within a substep Link moves in a
  straight line, exactly `v × dt`. **At most 5 substeps** (4 contacts): a frame that reaches its 5th stops there and the
  rest of its time is dropped. The game sometimes **undoes a frame**: the next frame starts again from the same place
  (seen after 5-substep frames that ended wedged between faces; not every such frame).
- **A contact** reverses the velocity's part along the normal at **20%** (−0.18 to −0.23 on every clean bounce) and
  keeps the part along the surface. Several contacts at once (edges, corners) give one blended normal. A surface
  already touched at a frame's start removes the pull's part into it (a slide along it; a face against the pull cancels
  it). Upward-facing slopes turn a downward pull into a launch, downward-facing ones (overhangs) the reverse; two
  vertical walls (a V) kill the horizontal speed in a few bounces. Collision is two-sided.
- **Link's shape:** contacts come with his centre 0.18–0.22 m from the face (standing, child). His collision box (the
  `hknpBody` from the game/phive.cpp chain: `+0x30` position, AABB `+0x60..0x74`) is about 0.7 × 1.42 × 0.7 and is stretched along
  the frame's motion; whole triangles touching it are collected.
- **Missed contacts:** faces are sometimes crossed with no contact at all, from either side, while others on the same
  path collide. Seen: on long steps (every miss on Kakariko's kerb was a step of 7.4–18 m; all 14 shorter crossings of it
  hit), and on a step starting right against the face after a contact (0.4–0.8 m steps). Where two triangles of the
  kerb's stone face meet, crossings within about 0.1 m of the shared edge hit (5 of 5) while crossings inside either
  triangle missed (28 of 28 long steps). The rule behind it is open. Air walls were never missed; the thin air-wall panel
  in the windmill's west doorway (x −7.5..−7.3) didn't collide with Link at all.
- **Where it was measured:** the kerb west of Kakariko's windmill, a stone face at x −11.69..−11.88 (y 97.96–104.72),
  a soil bank 0.3–0.5 m behind it, the turf's underside at y 104.1 over a cavity that runs east under the windmill floor
  (y 89.6–103.6) to the tunnel down to `BottomOfTheWell` (zone x −1.63..1.37, y 84.19..89.19, z 43.36..46.36). The
  windmill's walls are actor collision, not in the static tiles. A zone overlapped only by Link's stretched box didn't
  fire (the well); whether a zone crossed mid-step fires is open.
- **Open:** the missed-contact rule; frame 2's and later frames' share on the unmodified game; what ends the hold; what
  sets the release push.
- **Tools:** the teleport trail (MANUAL, actor options), and local scripts in `dumps/scripts/` (excluded from git; see
  its README): `cuccotp.py`, the GDB-stub watcher, and `cuccorun.py`, `cuccofaces.py`, `kerbplan.py` to analyse its log.
