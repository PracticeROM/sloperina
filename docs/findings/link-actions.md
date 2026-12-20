# Link's actions, items and animations

What Link is doing and how the module starts, reads or restores it.

## Link's actions: the BSA component and climbing

*1.0.0; 1.1.1 in brackets; climbing not solved.*

- The player AI asks for actions by **verb** through the BSA component `[[actor+0x270]+0x188]` (same offset in both
  builds); the current verb is the `u32` at `+0x54`: Wait 40, Walk 1, Fall 33, Swim 84, Climb (vines, walls) 70,
  ClimbLadder 71 (checked in game; after letting go it reads 32 then 0).
- `ExecuteBSASetActionVerb` (vtable `main+0x491A0F8`, enter `main+0x25DC2C0` [`0x262C160`]) builds a `0x60`-byte request
  and calls `main+0x93440(bsa, request, 1)` [`0xC08F0`]: NaN at `+0x0/+0xC/+0x18/+0x2C/+0x30`, `u32` `4` at `+0x24` and
  `0x11A` at `+0x28`, `0x10` at `+0x34`, optional variation at `+0x38`/`+0x40`, action slot `+0x48` (`0..4`: `0` main
  `[bsa+0x1C0]`, `1` weapon/sub `[bsa+0x1C8]`), verb `+0x4C`, flags
  `u16` `+0x50` (bit 0 and `0x100`: the two force booleans; `0x400` skips the controller at `[bsa+0x3C68]`), requester
  node `+0x58` (the game itself sends some with none, `main+0x973EC`). Generic builder: `main+0x2AFB200`.
- Schedulers (`Player.scheduler.*.module.ainb` in `Player_Base.pack`) choose the next verb from the current action;
  their selectors are native (`SelectorPlayerSchedulerWalk`, vtable `main+0x4AA5620`).
- **Restoring a climb failed:** forced ClimbLadder/Climb requests right after a teleport (flags `0x100`, then `0x501`)
  were never taken; Link stays in Fall. Starting a climb seems to need the grab found by the climb check
  (`FilterClimbingPlayerClimbCheck`, `IsEnableGrabClimbPlayer`, CCT `CharacterExternalPlayerClimb(Ladder)`);
  `ExecutePlayerClimbLadder`'s enter (`main+0x277D4E0`) sets player component flags (`+0xE50`, `+0xE38`) and clears
  `+0x150C`/`+0x1514`. Events can start Link climbing (event setting `IsPlayerEventStartWithClimb`, parsed at
  `main+0x60E8F4` into byte `+0xBB`): a lead.

## Ragdolling Link on demand

*V131072; from the disassembly, not yet checked in game.*

The game ragdolls Link in events with the AI node `ExecuteEventPlayerImmediateRagdollDown` (vtable: name getter
`main+0x49980A0`, enter `+0x50` = `main+0x26B3EC0`, update `+0x58` = `main+0x26B3FB0`, leave `+0x60` =
`main+0x26B42C0`). The same calls are in `ExecutePlayerSlippingDown` (enter `main+0x280C7A0`, leave
`main+0x280CE80`), the player's own slip-and-fall. **The menu's link > ragdoll (`features/link/ragdoll.cpp`) makes the enter's and
the leave's calls.**

- **Objects:** P = the player component `[[actor+0x270]+0x358]` (`main+0x944E50`). C = Link's ragdoll controller,
  `main+0x5F88C0(H)` with H = `[[[actor+0x270]+0x50]+0x20]+0x10` (the object before the controller property in
  `game/phive.cpp`'s chain; also `main+0x837620(actor)`). `main+0x5F88C0` walks H's list (count `+0x50`, entries `+0x58`)
  by type and returns NULL when none matches.
- **The enter:** `main+0x9339F0(P, 0.0)` (not followed); `main+0x972A40(P, &zero, 0)` and `main+0x92FDE0(P,
  &zero, 0)` set the body's linear and angular velocity (scaled by 60 when the bool is set); P`+0x1030` = 0;
  `main+0x933270(P, 0, main+0x4997FE8, 0xF, 0)` plays the AS whose names are at `main+0x4997FE8` (`SlippingDown`,
  `SlippingDownLand`) in P's slot 0 (slots of 0xD8 at P`+0x230`); then **start**: `main+0x3218D30(C, &req)`.
  `req` (0x30 bytes): `+0` actor, `+8` f32 1.0, `+0x1C` 1, `+0x20` 2, `+0x24` preset (0 here; 1 from the slipping
  node; indexes the name offsets at `main+0x3F0A39C`: `Default`, `BongoBongoClapEnd`), `+0x28` 0 (`Default`), the
  rest 0. It sets C`+0x17C` = 3 and asks for the reaction `ImmediateDown`.
- **The update** only drives C while Link is in the air (P`+0x13D0` bit 0 clear): `main+0x321C040(C, &drive)`
  then `main+0x38911A0(C)`. On the ground it does nothing to the ragdoll. `features/link/ragdoll.cpp` doesn't drive it, and of the
  enter it leaves out `main+0x9339F0` and the P`+0x1030` write (not understood).
- **The leave (end):** `main+0x3219090(C, &{actor, u8 0})` (returns at once while C`+0x17C` = 0), then P`+0x1C3E`
  |= 1. The slipping node's leave checks C`+0x188` = 3 first.
- **Bombs and big hits** don't use ImmediateDown: `ExecutePlayerReactionHugeHit` (vtable getter `main+0x27FCB70`, enter `main+0x27FB9C0`, update `main+0x27FC220`, leave `main+0x27FC3A0`; MediumHit enter `main+0x27FCF70`) asks C for a knock-back with `main+0x3217550(C, &req)` (C`+0x17C` = 1). `req` (0x40 bytes): `+0` actor, `+8` f32 1.0, `+0xC` f32 the hit's angle against Link's facing, `+0x10` f32 the throw's pitch (radians, up to pi/2; from a table via `main+0x27FCA50`), `+0x14` 12.0, `+0x18` 6.0, `+0x1C` 1, `+0x20` 2, `+0x24` the reaction (`main+0x3F0A218` table: `Rolling_Weak`, `Rolling_Medium` (HugeHit's default), `Rolling_Strong`, `Rolling_RestraintThrown`), `+0x28` the variant (`OnGround`, `InAir`, `InWater`, `Climb`, `Ride`, `LikeLike`, `Morpha`, `BongoBongo`), `+0x2C` 0 = `Default`, `+0x30` vec3 the direction (x, z kept, normalised into C`+0x118`), `+0x3C` 1, or 2 when the hit is more than 75 degrees off his facing. **`features/link/ragdoll.cpp` now does this** (medium, his facing as the direction, angle pi, pitch 0.35 guessed), not yet checked in game.
- **Not checked:** whether Link's normal AI lets the ragdoll last outside an event, and whether C`+0x17C` going
  back to 0 is how the game ends one itself (`features/link/ragdoll.cpp` logs C`+0x17C` / `+0x188` as they change, tagged
  `ragdoll:`). 1.0.0 offsets aren't known.

## The ocarina breath T-pose

*V131072 and 1.0.0, checked in game.*

- **Symptom:** after holding one ocarina note for 3-5 s, Link's arms T-pose whenever he runs holding a bomb. Not
  standing still. Idle fidgets, attacks, a boots change or reloading clear it.
- **Link's AS** (`romfs/AS/Player_Child.root.asb`, `Player_Adult`; version 0x41B, string pool at the header's word
  14) blends 9 layers (slots, header words 8/9, 0x10 bytes each: name, default bone group): Lower, Upper, RightArm,
  LeftArm, Face, Finger, Mouth, MaskChange, MaskEquip. 16 bone groups (header words 21/22, 0xC bytes: entries'
  offset, name, count; each entry a bone name and u16 0 in / 1 out, children included). Commands are 0x30 bytes
  from 0x80 (name first, node index last); nodes 0x24 bytes from 0x58D0 (u16 type, body offset at +8); type 3 plays
  an animation, type 27 is the node the breath's clip sits under (its label: "ocarina performance (includes Face and
  Spine) [for breathing]").
- **Cause:** a held note plays the command `DemoOcarinaBreath` in the Face layer (the player component P keeps the
  layer's index at P`+0xFEC` = 4; `main+0xA2CD98` compares the playing command's name with it). That switches
  the Face layer's bone mask from `Face_NoMouth` (Root out, Face_Root in, Mouth_Root out) to `OcarinaBreath` (Root
  out, Spine_2 in, Weapon_L/R and the ten finger roots out): the whole upper body. It happens on every breath, not
  only when the ocarina is cancelled during one. Nothing on the way out of the ocarina sets it back. Only Face
  animations that name their own group do: idle fidgets (`VoiceServic*`), `CutS1`, `BootsChange`, events.
  Until then the Face layer drives Link's chest and arms, and while he runs with a bomb, his arms are in bind pose.
- **Where the mask is:** slots S = `[[[[actor+0x270]+0x40]+0x18]+0x18]` (count S`+0x18`, entries S`+0x20` of 0x48
  bytes; the first qword is the slot's object O, `[O+0x10]` the playing command's name). Each O has a mask
  table T = `[O+0x17198]` (= O`+0x17238`), which holds the mask of the *next* layer (entry 3 holds Face's). I =
  `[T+8]` (vtable `main+0x4C12FD8`; T's is `main+0x4B48D68`, a generic wrapper): I`+8` capacity, `[I+0x10]` one
  byte per entry (0x80 in, 0x83 out), I`+0x1C` a count, `[I+0x28]` u32 entries with the skeleton bone index in
  the top 16 bits. Bone indices are the bfres skeleton's order (`romfs/Model/Player_Adult.Player_Adult.bfres`,
  FSKL: bone array at +0x10, 0x58 bytes a bone, name first): adult Root 0, Spine_2 0x06, Weapon_L 0x12, Weapon_R
  0x42, Face_Root 0x6B, Mouth_Root 0x89; child Spine_2 0x0B, Weapon_L 0x17, Face_Root 0x6B, Mouth_Root 0x8D.
  The same slot walk is in 1.0.0 (`main+0x5754D4`, same offsets).
- **Fix / feature:** `features/link/tpose.cpp` (link > bomb t-pose) writes entry 1 of the Face table as Spine_2 every frame (the
  game rebuilds the table on its next mask change; a single write lasted about a second). Unticking writes
  Face_Root back. It finds the table by its contents (entry 0 Root out, entry 1 Face_Root or Spine_2 in), so the
  slot it sits in doesn't matter. Face_Root is 0x6B in both skeletons, so the age comes from `AgeFeature::current`.
  `Face_NoMouth` uses only 2 entries (I`+0x1C` = 2): the Mouth_Root seen in entry 2 is left over past the count,
  and the game doesn't rewrite it. The first build matched on entries 1 and 2 together. After the game put entry 1
  back and left entry 2 at Weapon_L, nothing matched, so it stopped writing ("tpose: no Face mask table found").
- **1.0.0** (22nd November 2026, read from memory in Lichii, adult Link): 9 slots, every slot object's `+0x17198`
  pointing at its own `+0x17238` (MaskEquip's elsewhere), and the Face table in slot 3 (before FaceDefault's slot 4)
  with entry 1 Face_Root (0x6B), 2 entries in use: the same as v131072, so the offset is fixed for both builds and
  the mod no longer searches the slot objects for it.
- **Not checked:** child Link (indices from the child bfres, assumed to match as they do for adult), and which Face
  animation leaves the arms in bind pose while running. The T-pose itself was checked on 1.0.0 (adult) after the
  offset was fixed.

## Hookshot storage

*1.0.0; read live in Lichii.*

- **The record:** Link's AI component `A = [[actor+0x270]+0x3D8]` keeps a small hash map: buckets at `[A+0x20]`
  (0x38 bytes each: `+0x00` key, `+0x08` count, `+0x10` pointer to the records, 0xF8 bytes each), bucket count at
  `A+0x2C`. The longshot's record has key `0xAD28A0F2`, the hookshot's `0x9472DF51` (`main+0x2DAC3C0`, the code
  behind `QueryEquipmentUserTryGetHookshotHookState`, reads the current weapon's). In it:
  - `+0xA0` vec3: where the shot started (Link's hand); `+0xAC` vec3: the spot it aimed at, worked out again on
    every shot.
  - `+0xD8` u8: 1 while a hookshot action runs. `+0xDE` u8: the hook state: 0 idle, 2 flying out, 3 hooked and
    pulling, 4 coming back after a miss. `+0xE0` u8: ready; cleared as a shot starts, set again when it ends.
- **Storage:** a hit on the shot's first frame (a bomb's `DamageM`) ends the action before the hook flies (`+0xDE`
  never leaves 0) and before `+0xE0` is set again. The next shot goes 0 → 3 without flying and pulls Link towards
  the left-over `+0xAC`. `+0xE0` clear alone isn't storage: a normal shot that ends on a climbable net leaves it
  clear too, so the mod tells storage by a shot whose hook state never left 0.
- **Forcing it** (`features/link/hsstore.cpp`): on the frame `+0xD8` goes 0 → 1 with the state still 0, the mod writes the words a
  real bomb's `DamageM` left in Link's hit component `[actor+0x270]+0x2B8` (recorded live; frame numbers made
  current, the bomb put in front of Link). The level byte `+0x2D1` alone (2 = medium) isn't enough: the reaction
  also reads the hit's contact records (lists at `+0x210` and `+0x1338`).
- **The hook** is an actor named `Shootable_Hook` in the actor tree ([Actors, their life and position](actors.md#actors-their-life-and-position)): state at `+0x2C` (4 or 5 out, 6 put
  away), position at `+0x31C`, rotation 3x3 at `+0x328`. Both the longshot (`0xAD28A0F2`) and hookshot (`0x9472DF51`)
  buckets keep their own live `Shootable_Hook` actor simultaneously (weak `ActorLink` at `rec+0x20`; attachment
  `ActorLink` at `rec+0x38`; bone name `const char*` at `rec+0x50`).
- **Hookshot internals (1.0.0; disassembled and verified live in Lichii):**
  - **`ShootableComponent` (`c = [[hook+0x270]+0x3D0]`):** owns `c+0x18 == hook`, type `7` at `c+0xD8`, flags at
    `c+0x20`, current state index (`0..5`) at `c+0x24`, current state pointer at `c+0x30`, six state objects at
    `c+0x38[0..5]` (sizes `{0x68, 0x58, 0x110, 0x78, 0x90, 0x68}`: `state[0]` Idle, `state[2]` Flight `vtable
    main+0x4B0A108` with cached hit `ActorLink` at `+0xF8`, `state[3]` Hooked/Pulling `vtable main+0x4B0A200`), and a
    mirrored `0xF8`-byte cached record at `c+0x168`.
  - **`HitCheck` query (`table = [[hook+0x270]+0x338]`):** rows at `[table+0x20]`, count at `[table+0x2C]`, stride
    `0x10`, key `0x72CE0D7B`, vtable `main+0x4B06970`. `+0x4C` origin `Vec3`, `+0x58` direction `Vec3`, `+0x94` u16
    status (0 when idle), `+0xA8..0xD9` last result (`+0xD0` u32 body ID, `0xFFFFFFFF` when empty).
  - **Separate native `Bullet` collision controller (`root = [[[hook+0x270]+0x50]+0x20]`):** table at `[root+0xE0]`
    (count at `+0x08`, rows at `+0x10`, stride `0x18`), key `0x59F6B911` at `row+0x08`, controller pointer at
    `row+0x00` (vtable `main+0x4BD2270`), main physics body at `root+0x190`. In the controller: `+0x48` bit 0 =
    enabled, `+0x4C..0xDB` = 36 floats (current pos/rot3x3/vel/ang_vel at `+0x4C`, previous at `+0x94`), `+0xF0` =
    live contact set, `+0xF8` = mode (`2`). Native 1.0.0 entry points: enable `main+0x386BA20`, disable
    `main+0x386BA70`, set pos `main+0x386BB80`, set rot `main+0x386BC60`, set vel `main+0x386BBC0`, set ang vel
    `main+0x386BCD0`, update `main+0x386C380`; `ActorLink` bind `main+0x2ACC80` (`bool(link, actor, flags)`).
  - **Live stored state (idle → genuine HSS):** `ShootableComponent` stays in `state[0]` (`c+0x20 = 3`, `c+0x24 = 0`,
    `c+0x28 = 1`, `c+0x260 = 0x0E`, `c+0x262 = 1`; `state[0]+0x08 = 1.0f`, `state[0]+0x60 = 0`; `state[1]+0x10 = 1.0f`);
    `rec` holds `+0x10 = 2`, `+0xBC = 2`, `+0xCC/+0xD0/+0xD4 = 1`, `+0xD8 = 0`, `+0xD9 = 0x6A` (bit 5 `0x20` required
    by `main+0x2FECD14`; `cached_record+0xD9 = 0x2A`), `+0xDA = 1`, `+0xDE = 0`, `+0xDF = 0`, `+0xE0 = 0`, `+0xF4 = 7`.
    The `Bullet` controller stays enabled (`+0x48 & 1 == 1`) at the stored position with zero velocity while the main
    body is suppressed (`cct_force_no_hit`, bit 11 at `body+0x70`). Every physics step `BulletController::update`
    performs a static overlap test at that position and populates `[bullet+0xF0]`. On the next shot, if `Bullet`
    overlaps a hookshotable collider (producing live contacts), the hook jumps `0 → 3` and pulls Link to that
    position; if `Bullet` has 0 contacts (e.g. sitting slightly in front of a thin surface), the shot falls through
    to `0 → 2` (normal flight / fake storage).
- **What a stored shot does depends on the wall it meets:**
  - **Pull** (state 0 → 3): the hook glides out to the aimed spot and Link is pulled there.
  - **Dink:** the game runs it as a normal shot (0 → 2) and the hook bounces off within a frame or two (the mod
    logs it as "fake"). What decides pull or dink isn't known yet.
  - **Clip through a climbable wall or ladder:** the hook can stop about 0.2 behind the wall's face. The pull
    ends in front of it, but the climb then snaps Link to the hook's depth, behind the face; he lets go and falls
    behind the wall. Hookshot targets have no climb, so they don't clip.
- **1.1.1:** while pulling, it checks every frame that a real object is hooked and ends the shot cleanly if not.
  So a stored shot should just let go there (from the code, not tried in game). The mod's forcing is 1.0.0 only
  (`hs_hit_vt`, listed in 1.1.1's `absent`; the menu leaves the option out there); telling storage and drawing the hook only read, on both.
- **The hit's vtable** (the pointer the recorded `DamageM` left at `H+0x108`, `+0x148`, `+0x338`): 1.0.0
  `main+0x4910168`; 1.1.1 `main+0x4974A90` (its slot 3 names the same parameters, `TargetActor`, `MinRadius`,
  `Fovy`, `IsReferenceTargetPosOnce`, ..., and refers to the table 0x90 after it, as 1.0.0's does). The rest of the
  hit component's layout on 1.1.1 hasn't been checked, so it isn't used there.
- **Levitating with through walls off** also gives storage, without a hit: levitate holds Link still with
  collision on, the physics reports him standing on something (`[[actor+0x270]+0x358]+0x13D0` bit 0) but not
  grounded (bit 2), so items work in the air and a hookshot shot is cancelled on its first frame.

## Nayru's Love

*1.0.0; 1.1.1 in brackets; checked in game on 1.0.0.*

- The player component `[[actor+0x270]+0x358]` (getter `main+0x943FE0` [`0x944E50`]) holds the time left (float,
  frames) at `+0x1634`, its length at `+0x1638`, and `-1.0` at `+0x163C` whenever it's set or reset.
- Active = time left `> 1.19e-7` (`main+0x2E23590` [`0x2E77F70`]; feeds the blackboard `IsUsingNayruLove`). A frame
  update (`main+0xBF0138`) sets the barrier's sensor `[component+0x1138]` on or off from that, through
  `[[sm]+0x88](sm, [component+0x1138], on)` with `sm = [[[[actor+0x270]+0x40]+0x18]+0x18]+0x40`; so writing the time
  is enough to bring the barrier back or end it.
- Start: `main+0x2E235B0` [`0x2E77F90`] (from `ExecutePlayerUseNayruLove`, vtable `main+0x49673A0`) sets the time from
  the NayruLoveTime parameter × 60; the cast also costs 120 MP once. Reset: `main+0x2E23670` [`0x2E78050`] (from the
  AINB node `ResetNayruLove`, `main+0x28B8C40`) zeroes it and resets an anim value.
- The time is mirrored to a GameData float in `PlayerStatus` (member hash `0xD59B0D24`), read only when the component
  is built (a map load) and written from the component every frame, so a GameData restore alone doesn't bring it back.

## Guarding with a shield

*1.1.1; checked in game, 27th November 2026; 1.0.0 not checked.*

- **No shape decides it.** Each shield has a target box (`Tgt`, 0.8 × 0.8 × 0.2 m, on the sensor Object layer, its
  hit mask CustomReceiver alone) and a ChemicalObject sphere (0.3 m), both on whether Link guards or not; neither can
  touch an enemy's attack. What decides it is Link's `Life/DamageParameters/Player`: `GuardableAngleMaxDeg` 120
  (also `...ForToggle`), `BackwardAttackAngleMinDeg` 150, `IsUseGuardableAngleForToggle` false,
  `BackwardAtkAngleMinDegForToggle` 90; `SensorHitParam` `GuardBasePosZOffset` 0; `PlayerGameParam`
  `MoveShieldLimitAngleLeft/Right/Up/Down` 50 (the shield turns towards the attacker that far).
- **Measured** with a Deku Baba (Kakariko, adult, ZL held: guarding without a target is Link's main action 65,
  a blocked hit 142, a hit taken 134 with 16 frames of invincibility), Link placed 1.5 m from it at a bearing, the
  angle taken from his facing on the frame before the reaction: blocked at 1–83° and at −110°, −76°; hit at +115°,
  +131°, +136°, +139°. So about 110° each way from his front: 60° round the shield (120 in all) with the shield
  turned up to 50°, as the parameters read. Deku and Hylian alike; the Mirror Shield blocked in front and was hit at
  +130° (no bite landed between 70° and 110° with it). Lichii hung twice after the Baba was spawned (the known
  spawn hang). Guarding turns Link to the camera's direction
  within ten frames, and often towards the Baba, so most placements ended with it in front.
- **Shields differ** only in `ShieldParam.BadConditionAttackGuard` (attack conditions they can block: the Deku
  Shield has two false that the Hylian and Mirror have true, likely fire) and the Mirror Shield's light reflection
  (`LightReflect` chemical element, `MirrorShieldParam` beam absorbing) and Link's `ReflectShield` body (a 0.3 m
  capsule on his shield hand, entity layer Player, sub-layer mask HitOnlyBeam: beams only).
- **Not flat.** The guard direction is a 3D vector (`GuardDir`, `GuardDirection` in main) and the shield turns up
  and down as far as left and right (`MoveShieldLimitAngleUp/Down` 50), so what's guarded is every direction
  within about 60 + 50 = 110° of Link's front: a sphere with a 70° cone cut out behind. Above and below weren't
  measured (the Baba bites level); the check's code wasn't found (the parameter's loader is `main+0x2F6A360`, the
  angle at `+0x188` of its block, the toggle flag at `+0x1A5`; no function reading both was found).
- Drawn by features/views/hitview.cpp (**shield guard angle**) while Link's action is 65 or 142: that sphere (1.3 m, only for
  seeing it) at the shield's height, its back cone and rim.

## Held actors: the Lifter and Liftable components

*1.1.1; 1.0.0 in brackets; disassembly verified.*

- **Lifter & Liftable components:** Link's `PlayerLifterComponent` is `[[link+0x270]+0x2C8]` (vtable `main+0x4B4E6C8`,
  base `LifterComponent` `0x4B4C648`); a liftable actor's `LiftableComponent` is `[[actor+0x270]+0x2C0]`.
  - `lifter+0x2B0` (`u32`): state (`0` Nothing, `1` Setup, `2` BindWithLiftable, `3` OnlyLifting; `(s & ~1) == 2` is
    actively holding). `lifter+0x1A8`: 32-byte `ActorLink` holder whose inner 24-byte `ActorLink` starts at
    `lifter+0x1B0` (`entry` at `+0x1B8`, `gen` at `+0x1C0`, same layout as [The player camera](camera-and-rendering.md#the-player-camera)'s handles).
  - `liftable+0x2C` (`u32`, mask `0x11C` bound states), `liftable+0xC0` (`ActorLink` back to Link), `liftable+0x276`
    bit 2 (liftable enabled).
  - Native lift functions (matched in both builds):
    - `ActorLink::set(link, actor, flags)` `main+0xBC960` [`0xE4CE0`] (init with vtable `event_req_sub_vt + 0x10`,
      `+0x10 = 0x1FFFFFFFF`; destructor `event_req_sub_dtor`).
    - `LifterComponent::drop(lifter, reason, s0, s1)` `main+0x2E50DB0` [`0x2DFC500`].
    - `LifterComponent::forceLift(lifter, link, &key, flag)` `main+0x2E50E40` [`0x2DFC590`]: checks `canLift`
      (`0x2E50570` — requires lifter state 0, target running state 4/5, non-null LiftableComponent; no distance check),
      jumps straight to state `3` (`OnlyLifting`), binds `lifter+0x1A8`, and sends bind message `0x7A890000` to target.
    - `player_lift_anim(link_actor, link)` `main+0x30185B0` [`0x2FC3780`]: updates Link's lift animation params for the
      held actor's `LiftableType`.
- **Skipping pickup animation (`ExecutePlayerLift` & `SelectorPlayerSubSchedulerMain`):**
  - `ActionVerb` string table starts at `main+0x4B4ABC8` (`0` = `None`): `PreLift` `0x2A` (42), `Lift` `0x2B` (43),
    `InterruptDrown` `0x9D` (157), `InterruptStruggle` `0x9E` (158), `HoldItem` `0xED` (237).
  - `SelectorPlayerSubSchedulerMain` (`main+0x2B435B0`, init `0x11EEBF0`): routes verb `0x2B` (`Lift`, weapon/sub
    slot 1 at `[bsa+0x1C8]`) to `Player.sub.scheduler.lift` / `Player.sub.action.lift` (`ExecutePlayerLift`), whereas
    `0xED` (`HoldItem`) routes to `Player.sub.action.holditem` (inventory items in right hand).
  - `BSAComponent::setActionVerb` returns `0` on success and `3` if `[slot+0x7C]` bit 1 (`0x02`) is already set
    ("request already submitted this frame"); clearing bit 1 before submitting overrides an earlier scheduler request
    on the same frame.
  - `ExecutePlayerLift::enter` (`main+0x27E4FF0` [`0x2793440`]): when `player_comp+0xE40` bit 1 (`#2`) is set, skips
    the pickup animation and enters state `3` (already holding, `0x27E58F0`).

## Lank and Lonk, and changing the game's files at run time

*Beta; 1.1.1; checked in game, 26th November 2026.*

- **What decides the proportions:** child and adult Link are two actors (`Player_Child`, `Player_Adult`), each with
  its own model and its own `Component/AnimationParam` in its pack (`content:/Pack/Actor/Player_Child.pack.zs`,
  `Player_Adult.pack.zs`). Its AnimationResources name the animation sets by ModelProjectName: the child's
  `Player_Child_Demo_Animation`, `_01` to `_04` and `_Cba`; the adult's the same six (`Player_Adult_…`) plus
  `Player_Adult_02_H_Animation` and `Player_Dark_Animation`. The animations carry the bone lengths of the skeleton
  they were made for, so a model playing the other age's sets takes that age's proportions: the cutscene look
  (a scene made for one age played at the other) in normal play.
- **When the names are read:** when the game makes Link, which is only at a file load or an age change (a reload
  or a map change at the same age keeps him). It reads the age's pack through main's nn::fs imports (`OpenFile`,
  then `ReadFile(size_t *, FileHandle, long, void *, size_t, const ReadOption &)` in pieces of 902,912 bytes) or,
  when it read it before, makes him from what it kept: the AnimationParam file alone, in a 64 KiB block of its own
  (names at offset 0x124), seen to last across age changes; at other times the pack was read again.
- **game/game_patch.cpp (any file of the game):** wraps main's `OpenFile`, `CloseFile`, `GetFileSize` and three
  `ReadFile`s (`got_hook`). A patch names a file, a member and a fix that changes bytes in place. While it's on,
  opening its file reads it here (`romfs_read_zs`), runs the fix and answers that handle's size and reads with
  one zstd frame of stored blocks (no dictionary: the game decodes it; 1.18 MiB for the child's pack). Switching a
  patch also runs its fix on the copies the game kept: the ones found before at once, then a search (a piece each
  frame) for its anchor, a 4-byte aligned word, in memory regions up to the patch's size limit. For these packs
  that's regions up to 1 MiB: 1.1 GiB of the 9.6 GiB of readable and writable memory, about 4 s; all of it took
  20 s and cost frames. The copies found are remembered for the next switch.
- **features/link/remake.cpp (making Link again):** `RemakeFeature::start(age)` reloads the map Link is in, as it is named, with his age
  forced (features/link/age.cpp's `AgeFeature::reload_map_as`: the age set and DebugParam.IsSetChildhoodManually held through the load, as
  warps > override age does), so it works in a map with no version for the other age (GerudoFortress_Adult). One
  load when that changes his age, else two, through the other age and back (sword, shield and clothes come back).
  It starts once the search for kept copies has ended and no event runs, waits for each load's arrival event to
  end (a warp asked for during it is refused), and puts Link back where he stood. For any change that shows when
  Link is made.
- **features/link/lank.cpp:** two patches, one on each age's pack, whose fix swaps `Child` and `Adult` in the six shared names (the
  same length, so nothing moves), after checking the key and the age's list are there (the actor database also
  lists the names, without the key), and the **link > lank / lonk mode (beta)** menu: a mode (nothing, lank: the
  child's patch on, lonk: the adult's) and **apply and reload**, which switches the patches, sets warps > override
  age to the mode's age (nothing: disabled again) and makes Link again at that age (nothing: the age the map's
  name gives). Not kept in the settings.
- **Beyond these:** a new change to the game's files is a client of game/game_patch.hpp (and features/link/remake.hpp when it's read as
  Link is made); the shared files only call the modules' init, frame and menu functions.
- **Checked in game (26th November 2026, through the menu's own buttons):** in Kokiri Forest (child map) lank
  (two loads: Lank), lonk (one load: Lonk, an adult in the child map), nothing (the normal child); in Gerudo
  Fortress (adult only) lank (one load: Lank, a child in the adult map), lonk, nothing (two loads through the
  child: the normal adult). Link ended each where he stood. No restart in between. Not checked: 1.0.0, which has
  the same imports and files.
- **What didn't work:** changing the names only in memory once (the pack may be read again), the
  `Model/%s.anim.bfres` formatter calls (they name cutscene and model files, not these sets) and the BYML
  string-field reader of the parameter files (`main+0x2B5C480`, never called for them).
