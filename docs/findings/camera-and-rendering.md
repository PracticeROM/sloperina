# The camera, rendering and audio

The game's cameras, how the module draws into the game's picture, and the audio groups.

## The render camera

- **Camera** (`[[main+0x4E98068]+0x68]`): `+0x38` position, `+0x44` look-at, `+0x130` vertical fov (0.8727 =
  50 degrees), `+0x134/+0x138/+0x13C` sin/cos/tan of half of it, `+0x140` aspect (16/9); projection scales at
  `+0x9C` (1/(tan*aspect)) and `+0xB0` (1/tan). Lichii draws the picture in its largest child window
  (`win32.render_rect`).

## The player camera

*1.0.0; 1.1.1 in brackets.*

- **Where the player camera lives:**
  - The game's camera save (`1.0.0: main+0x288D980` → `0x2B39920`) reads an actor handle at `[[main+0x4C18B70]]+0x38`
    [`[[main+0x4C7E818]]+0x38`] (a GOT slot: read twice). Handle resolution (`1.0.0: main+0xCF90C0`): entry =
    `[handle+8]`, valid while `[entry+0x48] == [handle+0x10]`, actor = `[entry+0x40]`.
  - The player camera component is `[[actor+0x270]+0x360]` (`1.0.0` vtable `main+0x4AE94F8`, named `プレイヤーカメラ`),
    with its state at component `+0x5B8`. Link's own `[[link_actor+0x270]+0x360]` is not the active player camera.
- **State (`component+0x5B8`) and component layout (checked in game on 1.0.0):**
  - The camera view is `0x28` bytes (eye `+0x0`, look-at `+0xC`, FOV/angle `+0x24`), stored five times at `+0x450`,
    `+0x478`, `+0x4A0`, `+0x4C8`, and `+0x4F0` (`+0x450` is drawn; `+0x478..+0x4C8` ease toward target `+0x4F0`).
  - The camera's own save point (`1.0.0: main+0x2E2D4D0` → `0x2B1ADF0`) copies `+0x450` (`0x28` bytes) and orbit
    ranges (`0x868` `0x30`, `0x898` `8`, `0x8A0` `4`, `0x8A4` `8`, `0x8AC` `4`, `0x8BC` `8`, `0x8C4` `4`, `0x90C` `4`,
    `0x910` `4`) to `+0x914`; `0x2B1AE90` restores the orbit ranges and `0x2B1AEE0` hands the saved view to return-to
    actions (`ExecutePlayerCameraEventReturnSavePoint`).
  - Snap: `main+0x2E2D5D0(component)` [`main+0x2E821D0`] (→ `0x2B1AFC0` [`0x2B6E280`]) copies `+0x4F0` across the other
    four view slots when state `+0x7E4` is set, resets component params, zeroes `+0x810..+0x830`, and sets `+0x804` to
    `(1, 1)`. During arrival, state `+0x7F0..+0x850` holds the turn target (`+0x7F8 = 180`, `+0x81C` direction vector;
    zero otherwise).
  - The component itself holds duplicate float views/directions at `+0x130..+0x1B4` (`+0x148`, `+0x170`, `+0x194`,
    distances `+0x1A0..+0x1A8`) and `+0x208..+0x2EC` (`+0x208..+0x2F0`).
  - Hand-off timing: after a full area load with an arrival event, the arrival camera renders first and the player
    camera takes over ~190 frames later, observable when the drawn eye (`[[main+0x4E27C08]+0x68]+0x38`) matches state
    `+0x450`.
  - (`[[actor+0x270]+0x368]`, per-frame `1.0.0: main+0x2E2D9B0` from `0x2BCC9E0`, is a separate target tracker with
    look-at `+0x128` and rotation `+0x20..`.)
- **Camera AI action nodes (`ExecutePlayerCameraChase`, etc.):**
  - Camera logic runs as AI action node objects: `ExecutePlayerCameraChase` has vtable `main+0x4959790` [`main+0x49BE0B8`]
    (factory `1.0.0: 0xE0EE60`, enter slot 29 `0x2750A70` [`0x27A2510`] sets `[node+0x20] = camera_c + 0x5B8`), and
    `ExecutePlayerCameraKeep` has vtable `main+0x495C0C0` (`1.0.0`).
  - Polar maths (`1.0.0: 0x642690` [`1.1.1: 0x718800`], inverse `0x2B35E90`) computes `{distance, elevation, azimuth}` in
    degrees, eased via `0x27738F0`. In `ExecutePlayerCameraChase`, float fields at `+0x14C..+0x170` (smoothed offset and
    target), `+0x188..+0x1A8` (including elevation `+0x18C` and azimuth `+0x1A4`), and `+0x1C4` (distance) drive the view
    each frame.

## A free camera: the render camera's matrix, and what the world is streamed round

*1.1.1; 1.0.0 in brackets where checked.*

- **The picture:** the render camera `[[main+camera_ptr]+0x68]` (game/link.cpp's `camera()`) is a double-precision sead
  look-at camera: eye and look-at as doubles at `+0x60` and `+0x78`, as floats at `+0x38` and `+0x44`, up (floats) at
  `+0x50`. Its vtable (`main+0x4BF8A88` in 1.1.1) has its matrix function twice, slots 4 and 11 (`0x7139C0`, a leaf:
  `(camera, float out[12])`, from the doubles and up). It runs after the game's camera logic has set eye and look-at,
  so giving that one object a copy of its vtable with those slots leading to the module first (eye and look-at
  written, then the game's function) puts any view on screen, culled to it, with the overlays (which read the same
  camera) following. debug > free camera does this (features/debug/freecam.cpp); the object gets its own vtable back when it's off,
  and is hooked again when the game makes a new one. Checked in game (24th November 2026, 1.1.1): 100 m above Kokiri
  Forest and 450 m across Hyrule Field, and back.
- **Up:** the matrix is built with the camera's up as well (floats at `+0x50`), and the game's isn't straight up: its
  own camera leans it with its view (`0.215 0.968 -0.126` at Lon Lon Ranch, 1.1.1, written again every frame). Left
  as it was, the free camera's picture rolled by that much, the horizon crooked; features/debug/freecam.cpp sets it to `0 1 0` in the
  same hook (checked in game, 25th November 2026).
- **Not like this:** writing the player camera's views (`component+0x5B8`, +0x450..+0x4F0, [The player camera](#the-player-camera)) from the frame hook
  and snapping: the drawn eye the next frame was the game's again (the hook runs before the camera's update).
- **The traverse system** (what the world is placed round): the game interface `[[main+0x4E91888]]` [`0x4E21428`]
  holds at `+8` a store of 7 positions (vtable `main+0x4B99818` [`0x4B34748`]: `+0x20` set(pos, i), `+0x38` tryGet(out,
  i), `+0x48`/`+0x50` set/clear additional position i, at index i + 2). Index 0, the base, follows Link exactly
  every frame (logged once a second while he walked). Events put positions in 2 to 6 (`TraverseSetting`,
  `SetTraverseBasePos`), and `0x9B7ED0` [`0x9CF350`] `(mgr [main+0x4E91930], true)` traverses again, as
  `OneShotRequestInvokeTraverse` does.
- **Not enough for the world to follow a free camera** (tried in Hyrule Field, 1.1.1): with the camera's position in
  additional position 0 (index 2, read back each time) and a traverse every 50 m, 450 m from Link there was 1 actor
  within 80 m of the camera (and 73 round Link), the same as with neither (1 and 74); the terrain there stayed the far,
  simple version. Writing index 0 as well, from the frame hook and from the camera's matrix function, changed
  nothing either. So the terrain, and the actors that come with its areas, stream round something else (Link's own
  position, read where he's updated, is the likeliest). Moving Link with the camera would stream the world natively
  but sets off loading zones, triggers and voids.

## The scene's depth

*1.0.0, nxnative; checked 10th November 2026.*

- **The texture:** Depth32F (NVN `0x34`) at the render resolution: 1536x864, smaller under dynamic resolution
  (1457x820 seen), at offset 0 of the game's 305 MB render-target pool (flags `0x2a1`). The texture *object* is
  new every frame or two (16+ addresses, its texture-pool ID with it): never keep it, take it from the game's
  calls. Cleared to 1, test LESS, depth range 0..1, GL style (near = -w), no jitter in the projection.
- **Its copy:** right after its depth pre-pass the game copies it whole into a second Depth32F of the same size
  (`nvnCommandBufferCopyTextureToTexture`), then a half-size one the same way: one each per gameplay present.
  render/scene_depth.cpp takes the first full-size Depth32F copy since the last present (and a smaller one only if it's
  at least half the area of the last). The pre-pass is recorded on several command buffers, each object in an
  occlusion query (`ReportCounter` SAMPLES_PASSED / `ResetCounter`); no pass of the characters alone was found.
- **Later:** after its last use (the upscaler) the game places small HUD targets at the depth's own pool offset
  (177x40 RGBA8 at +0 ... +0x24600, 192x192 R8 at +0): on the console they overwrite its top left before the
  present (nxnative keeps textures of different formats apart, so there it stays whole). Read it at the copy.
- **Conversion:** the camera (`camera()`) holds sead's PerspectiveProjection at `+0x90`: the projection at `+0x9C`,
  device z scale / offset `+0x120` / `+0x124` (1, 0), near `+0x128` (0.1), far `+0x12C` (25000), vertical fov
  `+0x130`, aspect `+0x140`. Distance ahead = n f / (f - d (f - n)); d = f (1 - n / z) / (f - n).
  Link's torso read 3.41 m where the CPU projection put his middle at 3.54.
- **Memory:** the game's heap gave one 9.6 MB block but not 15 MB (a Depth32F the picture's size at 2560x1440),
  nor a second 5.3 MB block next to the 5.3 MB depth; held 1 MB blocks ran out at about 10 in gameplay. The
  pictures (`render/game_image.cpp`) showed it too: a tester's decoding of `Common.bntx` got its 10 MB window, then failed
  early on (after 5.6 and 8 of the 144.5 MiB it decodes) on the decoder's 17 KB and 41 KB blocks while the game
  loaded; on the Mac, 4.6 MB for the cached pictures wasn't there while gz's style still held its 23 MB of
  panels and see-through buffers.

## The world overlays over the game's pauses

*Both builds; checked in game on 1.0.0, 24th November 2026.*

- The overlays drawn in the world (features/views/airwall.cpp: air walls, void out, save positions, the hookshot's hook) were
  hidden whenever the game paused (`GameData::game_paused`), so the item wheel, which pauses the game, made them go and come
  back at once each time it opened and closed: flashing when it's opened and closed quickly.
- **The item wheel turns the game's camera** (the camera angle watch went from 329.5 to 58.3 with it open) and the
  game draws the world behind it from there, but the scene depth the module copies (render/scene_depth.cpp) isn't refreshed
  meanwhile. So with the overlays kept live, the depth-tested faces (the void shading, the fence and columns' sides)
  were dropped (`gpu::push_world_face` needs a fresh depth), and keeping the last depth with the live overlays tested them
  against the old view and smeared them over the wheel.
- **What's done instead:** while the game is paused, the last frame built stays as it was, with the depth it was
  drawn against (`scene_depth_set_keep_last`), and fades out over 20 frames where the overlays are hidden (the pause
  screen and map, and the item wheel with **hide world overlays over item wheel**, on at first); they fade in again
  after (`g_ov_fade` in app/runtime.cpp, applied in render/gpu/gpu_overlay3d.cpp). Off, they stay over the wheel as they were.
- **Telling the wheel from the pause screen:** the menu screen Enum (`0x578D41E1`) is `None` (`0xB6EEDE09`) for the
  R item list. When the user opened their wheel, the overlays were hidden as for a menu screen, so the wheel they use
  may set it; the log's pause line now gives the value. Enemy health bars (features/views/enemyhp.cpp) still go and come back at once.

## Drawing under the game's HUD

*1.1.1; checked in game, 27th November 2026; 1.0.0 not checked.*

- **Where the HUD goes:** the game draws its HUD into a picture of its own, 1920x1080 (NVN format 0x3F), with the
  scene composited in first, and its last pass (its own command buffer and queue, just before the present) binds
  that picture and then the swapchain texture and scales it up (draws not seen through the C entry points: in
  blocks it calls). So whatever is drawn into the swapchain texture at present time is over the HUD. Read back
  (remote `texdump`): two 1920x1080 targets had the hearts and the map in them; the full-size RGBA8 one is part of
  the scene's lighting.
- **Found by clearing a magenta rectangle** (remote `hudtest`) into a target right after the game's
  nvnCommandBufferSetRenderTargets, in its own command buffer, at each bind in turn. Per presented frame the main
  command buffer binds the picture about 10 times: the 2nd right after a 192x192 R8 target, the rest one after
  another. Cleared at the 5th or 6th, the rectangle is under the hearts and items and isn't drawn over; at the 3rd,
  4th or 8th it's over them. A clear after the last pass's bind of the swapchain texture is covered by the scaled
  picture.
- **What the module does** (render/nvn_hook.cpp): the HUD's picture is learnt from the last pass (the target it binds just before
  the swapchain texture); the world's lines and faces (air walls, hitboxes, guard sight...) are recorded at present
  time into a command buffer of ours aimed at it (gpuui's slots 2 to 4, our command memory after the panels'), and
  the game's command buffer calls it (nvnCommandBufferCallCommands) at the 4th bind of the picture in a row: the
  newest handle, kept until a newer one is ready (frames are recorded ahead of the present, so dropping it once
  called missed every other frame). A fence after each present guards the slot a frame called. 98% of frames get it;
  without a call (title, menus, before the picture is known) they're drawn at present time as before. Frame advance's
  held picture already has them when its frame did.
- **Why it's off (WORLD_UNDER_HUD 0):** the 4th bind in a row isn't a fixed point. Over a few hundred frames the runs
  of the picture's binds on a command buffer were 1 to 15 long (2: 1940 times, 6: 429, 9: 159, 10: 144...), so some
  frames called the overlays twice and some not at all (calls per present, 64 at a time: 60 to 65), and judging a
  present by whether its frame called them drew them again at present time after every gap (the game makes no frame
  for some presents, two for the next). The user saw it flash. A real marker for the HUD's start (the UI renderer's
  own command buffer or calls) would be needed.
- **The game's state after our block:** its HUD draws on correctly (its programs and pools set again; ours restore
  the texture and sampler pools).
- **Hooks:** wrapping the game's draw calls, EndRecording / SubmitCommands and CallCommands / CopyCommands for a full
  frame trace crashed the game about a minute in, three times (an abort in nn::fs::CloseFile from its "movie"
  module); wrapping only nvnCommandBufferSetRenderTargets ran four minutes clean. The trace is off unless built with
  FRAMETRACE_HOOKS.

## Audio sound groups and BGM mute (`aal::System` / `aal::GroupMgr`)

- `aal::System*` singleton lives at `*(main + 0x4E83178)` (1.1.1) / `*(main + 0x4E12D18)` (1.0.0) (`BuildOffsets::aal_system_ptr`).
- `aal::GroupMgr*` is at `[aal::System + 0x18]`: initialized when `*(u8*)(group_mgr + 0x08) == 1`. It holds a sorted
  array of 16-byte `{u32 crc32, u32 pad, Group* group}` entries (`u32 count` at `+0x840`, pointer at `+0x848`), searched
  by `GroupMgr::findGroup` (`main+0x103360` in 1.1.1 / `main+0xEFA80` in 1.0.0) using standard IEEE CRC-32 (`crc32b`,
  `0xEDB88320`, init `~0`, final `~crc`).
- The group hierarchy comes from `romfs/Sound/Group/GroupSetting.Product.100.byml.zs`:
  - `Bgm` (`0x95E06039`, `GroupFolder` -> `BgmDefault`, `BgmEndReverb`, `BgmEnemyBattle`)
  - `BgmInsideWorldFolder` (`0xA65EA6E1`, `GroupFolder` -> `BgmInsideWorld`, `BgmActorPlaying`)
  - `DemoBgmDefault` (`0xB78F0FDF`, `SoundGroup`, cutscene BGM without `DemoActor`/`DemoVoice`)
  - Separate non-BGM groups: `Fanfare`/`FanfareDefault`, `System`, `World/{PlayerFolder,ActorFolder (incl. OcarinaPlaying),EnvFolder}`, `Demo/{DemoActor,DemoVoice,PlayableDemoVoice}`.
- Every `aal::Group` has virtual `setMute(bool mute, float fadeTime)` at vtable `+0x68` (`GroupFolder::setMute`
  `main+0x37185C0` recurses to children; `SoundGroup::setMute` `main+0x3719090` drives `mMuteFader` at `+0x78`, with
  current gain at `+0x80`). `Sound::calcVolume` (`main+0x1D08E0`, at `0x1D09B4–0x1D09C0`) multiplies each sound's volume
  by both `group+0x15C` (`ManualDucking`) and `group+0x80` (`mMuteFader.current`), so `setMute` is independent of the
  game's own ducking system and resumes seamlessly on unmute. (Note: `Sound::setIgnoreDucking` `main+0x36CEA70` sets
  `[sound+1] |= 1`, which skips both `+0x15C` and `+0x80` for that sound.) `features/link/cheats.cpp` (`Cheat::MuteBgm`) mutes `Bgm`,
  `BgmInsideWorldFolder`, and `DemoBgmDefault` with a 0.05 s fade while leaving fanfares and all SFX audible.

## The module's own font

- **Using character 0x7F for an icon:** menu, log, splash, and input panels already use it as an
  invisible sizing marker. The 0.0.3 JS Height padlock made those markers visible throughout the UI.
  In 0.0.4 the 0x7F glyph is blank and the padlock uses 0x80. The real menu layout and font are covered
  by a host regression test that checks sizing markers stay blank; the menu and watch were also
  rendered headlessly. In-game verification of the correction is still pending.
