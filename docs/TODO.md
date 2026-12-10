# Code-health TODO

Tracked clean-up and refactor work for the C++23 tree, cross-referenced to [ARCHITECTURE.md](ARCHITECTURE.md).
File/line references are as of `5eeb46b` (`cpp_eh`); re-grep before editing, they drift.

Estimated total LoC reduction from sections 3–5: ~800–1,000 of ~40k handwritten lines. The main value is
consistency (one definition of each helper), host-testability, and layer hygiene rather than size.

Suggested order: **1 → 7 (P1/P3/P6 quick wins) → 4 (core additions) → 3 → 2 → 5 → 6 → 7 (P2/P4/P5)**.

---

## 1. Build & CI (do first)

- [x] **B1 — Run host tests in CI.** Added `make -j"$(nproc)" test` step in `.github/workflows/ci.yml`
  before `./docker-make dist DEBUG_INFO=`. (Runs directly on `ubuntu-latest`'s GCC 13+ because the
  `devkitpro/devkita64` image ships Debian 12's host GCC 12, which lacks C++23 `std::expected::and_then`.)
- [x] **B2 — Pin the Docker image.** `docker-make` pinned to
  `devkitpro/devkita64@sha256:1fc388c3a0d34bd2045a6dadcb1020e069d5f876a187fd705de14b4440c00282`.
- [x] **B3 — Real header dependencies.** Added `-MMD -MP` to `CFLAGS`, `CXXFLAGS`, `HOST_CXXFLAGS`, and the
  host C rule; dropped `$(HDRS)`; kept `| $(OBJDIR)/build_info.hpp` order-only; added `-MF $(@:.ok=.d) -MT $@`
  on `host_syntax` and `-include` for all `.d` files.
- [x] **B4 — Invert `HOST_LIB_SRCS`.** `Makefile` now lists `NSO_ONLY_SRCS` explicitly and derives
  `HOST_LIB_SRCS` via `filter-out`.
- [x] **B5 — Compiler/linker-assisted dead-code sweep** (completed one-off sweep):
  - `-Wunused-const-variable=2` on host found only 4 warnings: `core/types.hpp:47 kGameFps` (fixed with
    `inline`) plus the 3 already listed in X1 (`kPreActorInstanceId`, `kCompLiftable`, `kCameraMatrixOff`).
  - `-Wl,--print-gc-sections` on `ootgz.elf` surfaced candidate dead/test-only functions to review under X1:
    `game/game_patch.cpp` (`game_patch_hook_game` + `wrap_*`), `app/job_queue.cpp` (`JobQueue::cancel`),
    `render/gpu/gpu_context.cpp` (`mark_dirty`), `render/scene_depth.cpp` (`scene_depth_reset`).
- [x] **B6 — `-fno-math-errno`.** Added to `COMMON_FLAGS` and `HOST_CXXFLAGS`; dropped aarch64 inline asm in
  `fast_sqrtf` (`core/math.hpp`) and unified direct `__builtin_sqrtf` call sites (`airwall.cpp`,
  `watches.cpp`, `freecam.cpp`, `memfile.cpp`, `actors.cpp`) onto `fast_sqrtf`. Import allowlist verified.
- [x] **B7 — Layer check.** Added `check-layers` target run by `make test` (its allowlist of 3
  `features -> platform/svc.hpp` includes was removed by R1).
- [ ] **B8 — CMake migration (deferred; tooling benefit, not LoC).** Design notes:
  - Two configure presets — `switch` (toolchain file for `aarch64-none-elf-*`, `-nostdlib`, custom linker
    script) and `host` (tests, `mkips`, `nativepreview`) — plus a workflow preset that builds both. CMake has
    one toolchain per build tree, so the Switch tree gets `mkips` via either the host preset's output path
    (`-DGZ_MKIPS=…`) or `ExternalProject_Add`.
  - Alternative that removes the host compiler from the Switch build: `builds.hpp` is fully `constexpr`, so
    a TU can build the IPS byte image as a `constexpr std::array<u8, N>` in a named section and
    `objcopy -O binary --only-section=.ips.<build_id>` extracts it. Needs `mkips.cpp`'s writer logic made
    `constexpr` (it already uses `core/binary.hpp`).
  - Targets per layer (`gz_core` INTERFACE, `gz_platform`, `gz_game`, `gz_render`, `gz_app`, `gz_features`)
    built as OBJECT libraries for the NSO and STATIC libraries for the host. Target links alone cannot stop
    `#include "platform/svc.hpp"` while everything shares the `-Isrc` root: move `svc.hpp`, `got.hpp`,
    `nn_sdk.hpp`, `libc_imports.hpp` under a separate include root (e.g. `src/platform/sys/`, added only to
    `gz_platform`/`gz_game`/`gz_render`/`gz_app` PRIVATE include dirs) to make violations a compile error.
  - `.init_array` and import-allowlist checks move from inline awk (`Makefile:100-109`) to a
    `scripts/check_elf.sh` called by `add_custom_command(TARGET ootgz POST_BUILD …)`; `elf2nso` and the
    `dist` staging become custom commands / an install step.
  - `obj/build_info.hpp` → `add_custom_command` with an always-run stamp, writing only on change.
  - Gains: correct incremental deps, `compile_commands.json` (clangd in VS Code), CTest (`ctest -j`,
    filtering, VS Code test explorer), `CMAKE_CXX_CLANG_TIDY`. Check the pinned devkitA64 image ships
    `cmake` and `ninja`; otherwise derive an image.
- [ ] **B9 — Host test framework.** Tests are `assert` + `main()` (first failure aborts the binary, no
  filtering). Adopt **doctest** (single header, host only, never linked into the NSO); with B8, register via
  `doctest_discover_tests`.
- [ ] **B10 — clang-tidy pass** on `compile_commands.json` (from B8, or `bear -- make test`):
  `modernize-loop-convert`, `modernize-use-nodiscard`, `readability-redundant-*`, `misc-unused-*`,
  `bugprone-*`. Run on host config only.
- [x] **B11 — Parallel builds in `docker-make`.** Defaults to `-j$(nproc)` inside the container when no `-j`
  flag is present in `$@`.
- [x] **B12 — Archive `HOST_LIB_OBJS` into `libhost.a`.** `Makefile` builds `$(OBJDIR)/host_lib/libhost.a`
  with `ar rcs` and links each test binary against it.
- [x] **B13 — Avoid repeated `$(shell ...)` in `PACKAGE_VERSION`.** Guarded with
  `ifeq ($(origin PACKAGE_VERSION), undefined)` + `:=`.
- [x] **B14 — Optional `-g` in NSO builds + `-flto=auto` benchmark.**
  - Added `DEBUG_INFO ?= -g` (`Makefile`) and passed `DEBUG_INFO=` in CI `dist`.
  - Added opt-in `LTO ?=` hook. Benchmark with `LTO=-flto=auto`: `.text` shrank **20.4%** (`936 KiB` →
    `745 KiB`, `subsdk9` `1.2M` → `1.1M`) and passed `.init_array` + `lib/imports.txt` checks; surfaced one
    `-Wstringop-overflow=` warning in `app/remote_game.cpp:238` (`trace_text` → `StringSink::append`) to
    inspect before enabling LTO by default.
- [x] **B15 — Link-time guards for `.fini_array` and `.data` bloat.** The `ootgz.elf` rule rejects any
  `.data` object of 4 KiB or more (`nm -S`). `.fini_array` is discarded by the linker script (P3).

Not recommended: **ETL** (containers hold internal pointers → non-zero init → `.data`, conflicts with the
`.bss`/`constinit` rules in §1.2/§4.1) and **{fmt}** (`FMT_THROW` paths call `abort` under
`-fno-exceptions`, locale/`std::string` dependencies; fights `lib/imports.txt`). M3 covers the need.

---

## 2. ARCHITECTURE.md corrections

- [x] Feature count updated to 39 (was 37).
- [x] Added `src/features/views/savepos.{hpp,cpp}` (AutoSaveMgr slot view + safety search) to §2.
- [x] Added previously undocumented files to §2: `app/remote_game`, `app/remote_menu`, `app/remote_debug`,
  `features/debug/debuginfo`, `render/overlay_palette.hpp`, `render/gpu/gpu_hud_internal.hpp`,
  `tests/fakes/fake_svc.hpp`.
- [x] Removed port history (§4 C→C++ mapping, §5 staged port plan, and C-ceremony framing in §1.1/§3.5)
  and renumbered former §6 → §4.
- [x] Recorded the three features calling `svc::query_memory` directly in §4.4 (`interactview`, `debuginfo`,
  `memview`, allowlisted in `make check-layers` until R1 lands).
- [ ] After B8, replace the Makefile description in §3.6/§4.3 (`libhost.a`, `NSO_ONLY_SRCS`, `.SECONDARY`).

---

## 3. Dead / redundant code & comments

- [x] **X1 — Unreferenced constants.** Removed `ui_theme.hpp kBandLightRgb`, `camera.cpp kCameraMatrixOff`,
  `memfile_actors.cpp kPreActorInstanceId`, `kCompLiftable`. Kept the unused entries of the complete code
  tables (`game_font.hpp` `glyph::*`, `cpu_ui.hpp` `gfx_icon::kWrench`, `nvn_types.hpp kNvnPoolCpuCached`).
  B5 function candidates:
  - `game_patch_hook_game` + `wrap_*` were dead because the hook was **never installed** (lost in the port:
    master's `ootgz_module_init` called `gamepatch_hook_game` after `lank_init`), so
    `game_patch_available()` was always false and Lank/Lonk never applied. Fixed: `ootgz_module_init`
    (`app/runtime.cpp`) now installs it after the features' `on_module_init`, and `LankFeature` registers
    its patches in `on_module_init` instead of `on_init` (so files read at boot are marked `read`).
    Needs an on-console check of Lank/Lonk.
  - `JobQueue::cancel` and `scene_depth_reset` are test-only (`test_settings`, `test_render_format`); kept.
  - `gpu_context.cpp mark_dirty` has 3 callers in the same file; no change.
- [x] **X2 — Redundant `core/` API.** Removed `append_uint_padded` / `append_hex_padded` (and their
  `FixedString` forwarders), `gz::clamp` / `clampf` (→ `std::clamp`; `markers.cpp clamp_i32` and the
  `voidmap.cpp` slope lambda removed, `game_image.cpp clamp01` kept as a one-liner) and `abs_f` / `abs_d`
  (→ `std::abs`; no constant-evaluated call sites). NSO import allowlist still passes.
  - Remaining: `FixedString`'s four forwarding appenders collapse to one `cat` forwarder once M3 lands.
- [x] **X3 — `kPi`.** One definition in `core/math.hpp` (`kPi = std::numbers::pi_v<f32>`, plus `kTwoPi`,
  `kDegToRad`, `kRadToDeg`) replacing the 7 local `kPi`s, 3 local `kTwoPi`s, 2 local `kDeg`s and 7 inline
  `3.14159265f` / `6.2831853f` literals (`watches`, `cuccotest`, `memfile_camera`, `trail`, `airwall`,
  `game/actors`, `game/link`). `position.cpp` (f64) uses `std::numbers::pi` directly.
- [x] **X4 — Local duplicates of `core/` helpers.**
  - `hitview.cpp` `dot`/`cross` → `Vec3::dot`/`cross`/`len_sq`; `at<T>` in `hitview.cpp` and
    `app/remote_debug.cpp` → `load_le<T>` (`load_le<Vec3>` for packed float triples). `guardview.cpp`'s
    `at()` is a geometry helper (point on a guard's ring), not a byte reader; left as is.
  - `sane(f32)` / `finite3` are magnitude checks, not finiteness checks: added `is_bounded(v, limit)` and
    `Vec3::bounded(limit)` to `core/math.hpp` (NaN fails both) and kept each site's limit (`1e7f` / `1e6f`).
  - `drownview.cpp starts_nocase` → `istarts_with`; `actors_menu.cpp has_piece` → `icontains` (both new in
    `core/string.hpp`, next to `iequals`).
- [x] **X5 — Feature registry.** `features/registry.cpp` is now a `constinit const std::array<Feature*, 39>`
  of `&features::g_x`; each `constinit XFeature g_x{}` moved out of its anonymous namespace with
  `extern constinit XFeature g_x;` and an `inline x_feature()` accessor in the header.
- [x] **X8 — Feature objects in `.data`.** `nm -S` shows all 39 `features::g_*` in `.data` (4.1 KiB total,
  largest `g_enemyhp` 784 B). Every one holds a relocated vtable pointer, so zeroing member defaults cannot
  move any of them to `.bss`; no change.
- [x] **X9 — Float magnitude limits.** Added `game::kPlausibleCoord` (`1e6f`, positions read from game
  objects), `kMaxWorldCoord` (`1e5f`, positions written back) and `kMaxVelocity` (`1e4f`) to `game/env.hpp`.
  Used by `hitview`, `trail` (were `1e7f`), `drownview`, `voidmap` (`has_bounds` now also checks `mx.y`),
  `memfile_actors` (`finite_f32`/`finite_vec3` → `world_pos`), and `game/phive.cpp` (local
  `is_finite_bound`/`is_valid_vec` → `is_bounded`/`Vec3::bounded`). The pointer-plausibility guards stay
  with R2.
- [x] **X6 — Port-history comments.** Rewrote all listed lower-layer and feature comments (plus
  `core/triple_buffer.hpp`) to describe behaviour and compatibility requirements directly instead of
  referencing `master`'s C files.
- [x] **X7 — `(void)param;` casts.** Removed unused-parameter `(void)param;` casts in `app/feature.hpp`,
  `app/settings.hpp`, `host/native_ui.cpp`, `platform/sd_ipc.cpp`, and `render/overlay3d.cpp` (leaving
  parameters unnamed instead).

---

## 4. Core additions (enablers for section 5)

- [x] **M1 — `Vec3` operations.** Added `len_sq_xz()`, `length()`, `length_xz()`, `normalized()` (zero vector
  for zero length) and free `dist`, `dist_sq`, `dist_xz`, `dist_sq_xz` to `core/math.hpp` (finiteness is
  covered by X4's `bounded`). Converted the `Vec3` sites in `savepos` (local `distance` removed), `airwall`,
  `voidmap`, `guardview`, `interactview`, `hitview`, `trail`, `cuccotest`, `placer`, `remake`,
  `app/remote_game` and `game/camera`.
  - Left as is: sites working on `std::array<f32, 3>` / `f64` / mixed-scale axes (`memfile.cpp` void-ring
    distances, `memfile_actors.cpp` dead-actor radius, `levitate.cpp` speed steps, `trail.cpp` jump and
    accumulation, `guardview.cpp` rail segments, `placer.cpp place_distance_sq`, `voidmap.cpp` edge steps
    and integer grid cells) and 2D screen-space math in `render/`. They become candidates once those
    values are read as `Vec3` (see R2/R3).
- [x] **M2 — `FixedVec` erase/find API.** Added `remove_at(i)`, `erase_if(pred)` (order-preserving, returns
  count), `insert_evict_front(v)` and `find(pred)`; the type stays trivially destructible. Added
  oldest-to-newest `begin()/end()` to `RingBuf`. `markers.cpp remove` and `JobQueue` (`erase_at` removed,
  `submit`/`is_pending`/`cancel`) now use them. `insert_evict_front` has no user until R4.
- [x] **M3 — `StringSink::cat(args...)`.** Added with tags `Hex{v, width, upper}`, `Fixed{v, decimals}`,
  `Pad{v, width, fill}` (`bool` and bare floating-point arguments fail a `static_assert`). `FixedString`'s
  forwarders collapse to one `cat`. Converted ~895 `append*` calls into ~600 `cat` calls, merging consecutive appends to the same sink
  (including `push_back('c')`); `.text` shrank ~6 KiB.
  - Remaining ~25 `append*` calls are multi-line, brace-initialised (`append({p, n})`) or `append_int(v,
    base)`; convert when touching those files.
- [x] **M4 — `[[nodiscard]]`.** Added to every `Result`-returning declaration not already marked (`core/binary.hpp`,
  `platform/memory.hpp`, `platform/fs.hpp` helpers and `ScopedFile`/`ScopedDir`, `platform/swkbd.hpp`,
  `app/settings.hpp`, `features/saves/memfile.hpp`, `platform/fs.cpp ok_or`). No call site was discarding a
  result.

---

## 5. Push shared code into lower layers

- [x] **R1 — Memory-region helpers in `platform/memory`.** Added `Region`, `region_at()`,
  `is_executable()`, `for_each_region()`, `heap_region()`, `aslr_region()`, `total_memory()` and
  `used_memory()` (`platform/regions.cpp`, built for host and Switch; the host build uses the `fake_svc`
  stubs, so `game_patch` stays host-testable without an `IMemory` virtual). Converted `game_patch.cpp`
  (3 sites + ASLR range), `got.cpp` (2), `interactview.cpp` (heap scan), `debuginfo.cpp` (heap walk via
  `for_each_region`) and `memview.cpp`. No feature includes `platform/svc.hpp` now; the `check-layers`
  allowlist is gone and `svc::kPermX` was removed. `SafeMem::is_mapped` keeps its own cached query.
- [x] **R2 — One set of guarded-read helpers.** `game/env.hpp`: `read_opt<T>`, `read_or<T>`, `read_ptr`
  (free functions over `IMemory*`, and `GameEnv` members), plus the `aligned_ptr()` and
  `plausible_heap_ptr()` predicates. `IMemory::read` already rejects null/low and misaligned addresses,
  so the per-view `addr >= 0x1000` guards were dropped. Converted hitview (its `rd_ptr` keeps the heap
  check), guardview, savepos, voidmap, interactview (its `read_ptr` keeps the aligned-result check),
  drownview, trail, `app/remote_debug.cpp`, and the guard literals in cheats, hsstore, memfile_actors
  and savebackup.
- [x] **R3 — Pointer-chain helper.** `GameEnv::follow(base, {offs…})`, `follow_main(global_off, {offs…})`
  and `read_at<T>(base, {offs…}, last)`. Converted the `.follow().and_then(...)` ladders in `link.cpp`
  (5), `actors.cpp` (5), `phive.cpp` (5), `events.cpp`, `pouch.cpp`, `camera.cpp` and `env.cpp`
  (`scene_components`). `GamePtr`/`singleton()` remain for the callers that keep a `GamePtr`.
- [x] **R4 — Per-actor selection set + `actor_alive()`.** `game::PerActorSet<Entry, N>` (`find`,
  `find_or_add` evicting the oldest, `remove`, `drop_gone`) and `actor_alive()` with
  `kActorStateRunning`/`kActorStateRunningLast` in `game/actors.hpp`; used by interactview, guardview and
  hitview (its parts bitmask entry). The `state 4..5` checks in interactview, guardview, enemyhp, drownview,
  placer and hitview use them. Moved 13 array+count pairs onto `FixedVec` (hitview found/seen,
  interactview found and door nodes/ctrls/held, guardview guards/found, drownview shown, voidmap
  walls/shift quads, flaglog fields/strings); added `FixedVec::truncate()`. Left as arrays: voidmap `posts`
  (an open-addressing hash table), voidmap `edges` (parallel `edge_step` array), interactview per-client
  arrays (four parallel arrays sharing `n_clients`), drownview `rate` (a ring) and per-info counters.
- [x] **R5 — Budgeted overlay emitter.** `render::BudgetedOverlay{Overlay3D&, xray, Style{max_lines,
  max_faces, line_width, face_alpha}}` in `render/overlay3d.hpp` replaces the `Emit` classes in
  interactview and voidmap and hitview's global line/face counters. The shape helpers stay in their views:
  hitview's `arc`/`capsule_mesh`/`sphere` depend on its camera state and outline switch, and guardview's
  `ring_lines`/`band_lines`/`sight_faces` on its guard geometry.
- [x] **R6 — SD paths and directories.** `platform::kSdDir` is the one settings root;
  `platform::sd_path<"rel">()` builds a static path under it at compile time, and
  `platform::ensure_dir_path(fs, path)` creates each directory down to `path`. All `"sd:/sloperinaGZ…"`
  and `"ootgz:/sloperinaGZ…"` literals in code (settings, remote, game_image, markers, flaglog, physdump,
  frametrace, memfile, savebackup) use them; the `create_dir` chains and savebackup's `make_archive_dirs`
  loop call `ensure_dir_path`. flaglog's hand-rolled append uses `platform::append_file`.
- [x] **R7 — Menu helpers.** `app::environment_page(root, name, hint, body, status)` in
  `app/ui/builder.hpp` (guardview, hitview, interactview). airwall (a two-row footer under its own
  "collision" heading) and voidmap (under scene, not environment) keep their own pages.
  `app::remote_toggle_verb(verb, cmd, args, flag, out)` replaced the identical toggle-by-verb `on_remote`
  bodies (guardview, interactview, voidmap, flaglog, hitview, watches); M5's verb tables replaced it in
  turn with `remote_toggle_flag` calls.
- [x] **R8 — UI curves out of the GPU backend.** `hermite`, `ease_out_quint`, `smooth` and `fade_ramp`
  moved to `render/ui_curves.hpp` (pure, host-built). No backend-neutral menu layout: `cpu_ui.cpp` and
  `host/native_ui.cpp` lay out a fixed bitmap-glyph grid and share no geometry with `gpu_menu.cpp`'s
  font-metric layout, so `measure_menu` stays with the GPU backend.
- [x] **R9 — Remote argument/reply helpers** (`app/remote_args.hpp`): `ArgReader{word(), dec(), hex(),
  real(), dec_or(), hex_or()}` and `reply_err(out, parts…)`. Converted `remote_debug.cpp` (findref,
  peek, nohit, hudtest, attention; `parse_hex` removed), position's `place`, remote.cpp's 26 `fail()`
  calls (helper removed) and remote_menu's `fail()`. `ok` replies have no common shape (`ok frames=…`,
  `place ok`), so there is no `reply_ok`. `remote_game.cpp`'s condition parser keeps `next_token` (it also
  slices its remainder by hand).
- [x] **R10 — `gpu_context.cpp` quad helpers and split.** `push_rect_alphas(x, y, w, h, rgb, {4 alphas})`
  replaces the per-corner `rgb_to_gpu` blocks in `draw_band` / `draw_faded_strip`. The 1,501-line file is
  now `gpu_context.cpp` (procs, init, frame submission; 786 lines), `gpu_atlas.cpp` (atlas slots, shapes,
  glyphs, text, 2D lines/triangles), `gpu_draw.cpp` (quads, rects, bands, depth-tested quads) and the
  internal `gpu_state.hpp` (shared NVN state as `inline constinit` in `gpu::detail`).

---

## 6. Modern C++ & structure

- [x] **M5 — Table-driven remote dispatch.** `Feature::remote_verbs()` returns a
  `std::span<const app::FeatureVerb>` (`{name, member function}`, built with `app::feature_verb()`)
  in place of `on_remote`; each verb is its own `remote_<verb>(args, out)` member. `app/remote_args.hpp`
  adds `RemoteVerb` (free-function verbs), `find_verb()` and `run_verb()`. `dispatch_line` looks up the
  controller's own verbs (`verb_onerr` … `verb_fire`, `run_input`), the core table (status, echo,
  event, flag, …), `remote::menu_verbs()`, `remote::debug_verbs()`, then each feature's table.
  `run_script_verb`, `run_menu_command`, `run_debug_command` and `remote_toggle_verb` are gone.
  Feature verb names now match in any case.
- [x] **M6 — `std::bit_cast` / `load_le` instead of memcpy punning.** `core/binary.hpp` adds
  `store_le(p, v)` and `bytes_of(obj)` / `bytes_of(ptr, n)` (byte spans, const-correct). events,
  actors (`std::ranges::copy`), memview (`std::bit_cast<f32>`), trail, voidmap and savebackup use
  them, and every `std::span<u8>(reinterpret_cast<u8*>(x.data()), sizeof(x))` byte view (interactview,
  drownview, voidmap, markers, settings, remote, flaglog, frametrace, memfile.hpp, `IMemory::read`/
  `write`, `read_guest_cstr`, camera's vtable copy) is `bytes_of`.
- [x] **M7 — `std::span` instead of pointer + length.** `platform::span_at(addr, n)` holds the
  `reinterpret_cast` for `game_patch.cpp`'s fix windows. hitview's `rel_array` and `polytope` take the
  shape as `std::span<const u8>` (no separate size). markers' `g_io` views use `bytes_of`.
- [x] **M8 — Consistent state machines.** `CuccoTestFeature` holds
  `std::variant<Off, Move, Settle, Start, SetDown, Fall, Grab>` with each state's data (way points,
  settle attempts, presses, grab height) in its alternative and a `frame()` per state; `frames_` (frames
  in the current state) and `tries_` (catches across retries) stay members. `TitleFeature` has no
  exclusive phases (its counters run side by side), so they moved into one `std::optional<Run>` that
  `start()` sets and `stop()` clears.
- [x] **M9 — Split long functions.**
  | Function | Now |
  |---|---|
  | `InventoryFeature::on_menu` | `build_status`, `build_equips`, `build_link`, `build_items`, `build_ammo`, `build_equipment`, `build_collection`, `build_quest_items`, `build_songs`, `build_dungeons` |
  | `emit_overlay3d_gpu` | `View` context + `emit_tris`, `emit_lines`, `project_bars`, `draw_bar`, `emit_bars`, `emit_labels` |
  | `MemfileFeature::on_frame` | `handle_binds` + one `frame()` per state; transitions happen in place, the `NextAction` deferral is gone |
  | `PlacerFeature::on_frame` | `press_frame`, `move_frame`, `aim_frame` |
  | `PlacerFeature::on_ui_frame` | `describe_under`, `describe_list`, `fill_panel`, `fill_guide` |
  | `encode_szm` | one `write_<section>()` per section |
  | `rebuild_browser_page` | `add_browser_actions`, `add_browser_entries`, `add_file_row` |
  | `host/mkips.cpp main` | `build_for`, `layout_problem` (all cave/slot checks, before the file is opened), `write_hook`, `write_locks`, `write_no_void`, `write_trail`; output byte-identical |
  | `build_menu_tree` | `kRootCategories` table + `register_root_categories`, `build_settings` (+ menu settings / frame advance / rebind), `build_about` |
  | `CuccoTest::on_frame` | with M8 |
  `measure_menu` (76 lines) and `draw_row_game_icon` (31 lines) are already short and stay.
- [x] **M10 — Keep as is:** plain (unscoped) enums used as array indices (`hitview.cpp:106`, `trail.cpp:61`,
  `guardview.cpp:92`, `drownview.cpp:113`, `interactview.hpp:17`, `guardview.hpp:21`); `enum class` would
  only add casts.

---

## 7. Binary, RAM & runtime savings

Measured against `bin/ootgz.elf` (`5eeb46b`): `.text` `936 KiB`, `.rodata` `791 KiB`, `.rela.dyn` `351 KiB`
(14,977 relocations), `.data` `1,088 KiB`, `.fini_array` `72 B` (9 entries), `.bss` `8.59 MiB`.

After P1–P6 (`.text` / `.rodata` / `.rela.dyn` / `.data` / `.bss` in bytes): 960,172 / 810,662 / 364,896 /
1,117,080 / 9,008,760 → 938,188 / 883,590 / 61,968 / 39,480 / 7,841,304, with no `.fini_array`.

- [x] **P1 — Move accidentally-initialized globals from `.data` to `.bss`.** Zero defaults, with the sentinels
  set where the state starts:
  - `Overlay3DList::fade` / `hit_fade` are `0` (every publish sets both).
  - interactview: `Model::half` is set to `0.01f` in `read_model`; `Shown::front` / `side` start zero (set on
    every scan).
  - hitview: `outline = true` → `no_outline = false`; `BudgetedOverlay::style_` defaults to all zeros.
  - placer: `cycle_at` / `place_at` / `places_at` are set to `-1` in `start()`; `normal` starts zero
    (`settle()` sets it).
  - `RemoteController::Talk` gains `choosing` (`choose` is `0` unless set); `tool_paused_at_` holds
    1 + the frame (0 for never); `Condition::metres` is set to `10` in `parse_condition`.
  - guardview `Guard::front_z` starts zero (set on every scan).
  - drownview: `Counter` defaults are zero and the counters are made with `{.last = -1, .quiet = 1000}`;
    `active` / `last_index` / `since` / `lock_index` are set in the new `on_init()`.
  - game_image `IconMeta::box` starts zero; `game_image_icon_box` gives the full quad until it is computed.
  - `g_cucco_scratch` went with P5.
- [x] **P2 — Generated tables without relocations.** `tools/gendata.py` (`StringPool`) and
  `tools/actornames.py` (`write()`) put each generated file's strings in one char array and store `uint32_t`
  offsets (0 for none). `strref.h` gives C++ a `Str<strs>` that converts to `const char*` and
  `std::string_view`. Quest stages are `first_stage` into `data_quest_stages` (`quest_stages(q)`).
  `flagname()` / `flagchoice()` are C++-only now. The `extern "C"` wrappers around the generated includes
  were dropped (the headers have their own). Relocations 14,977 → 2,578.
- [x] **P3 — No `.fini_array`.** `lib/ootgz.ld` discards `.fini_array` and `.text.exit`: the module is
  never unloaded, so no global destructor can run. (An `Immortal<T>` wrapper cannot hold a `T` with a
  non-trivial destructor in a `constinit` union before C++26.)
- [x] **P4 — Shrink `g_menu`.** Page items are `MenuItems`: up to 8 chunks of 8 items from one pool of
  512 chunks (`g_items`, 640 KiB) shared by every page; `clear()` gives a page's chunks back and `reset()`
  empties the pool. `g_menu` 2.52 MiB → 28 KiB. The features' menus need 291 chunks (204 pages, 1,614
  items, at most 37 on a page); `kMaxMenuPages` stays 256.
- [x] **P5 — Share capture scratch.** `game_scratch()` (`core/alloc.hpp`) is a `ScratchArena` over one
  152 KiB `.bss` block; `ScratchArena::array<T>(n)` carves value-initialized arrays from it. The memfile
  actor, held-actor and session-field captures and the icon downsampling take their buffers from it
  (246 KiB of separate buffers before).
- [x] **P6 — Paused-frame overlay copies only used elements.** `FixedVec::assign_active` and
  `Overlay3DList::copy_active_from`; `TripleBuffer::write_buf_carry()` uses `copy_active_from` when `T` has
  one. Once the overlays have faded out while paused, one empty frame is published and no more until unpaused.
- [x] **P7 — Recover `.text` growth from sections 5–6.** After P1–P6 `.text` is 938,188 bytes, below the
  section 4 build (951,468), so no helpers were moved out of line.
