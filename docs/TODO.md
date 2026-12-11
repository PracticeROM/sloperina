# Code-health TODO

Open clean-up and refactor work for the C++23 tree, cross-referenced to [ARCHITECTURE.md](ARCHITECTURE.md).

---

## 1. Build & CI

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
  - `.init_array` and import-allowlist checks move from inline awk (the `ootgz.elf` rule in `Makefile`) to a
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
- [ ] **B14 — LTO.** The opt-in `LTO ?=` hook (`Makefile`) with `LTO=-flto=auto` links (`subsdk9` about 5% smaller),
  but warns `-Wlto-type-mismatch` on every generated table (`src/game/generated/`): C declares their string fields
  `uint32_t`, C++ sees them as `Str<strs>`. That is to be settled before LTO is on by default.

Not recommended: **ETL** (containers hold internal pointers → non-zero init → `.data`, conflicts with the
`.bss`/`constinit` rules in §1.2/§4.1) and **{fmt}** (`FMT_THROW` paths call `abort` under
`-fno-exceptions`, locale/`std::string` dependencies; fights `lib/imports.txt`). M3 covers the need.

---

## 2. ARCHITECTURE.md

- [ ] After B8, replace the Makefile description in §3.6/§4.3 (`libhost.a`, `NSO_ONLY_SRCS`, `.SECONDARY`).

---

## 3. Code

- [ ] **M3 — `StringSink::cat(args...)`.** About 60 `append*` calls remain (multi-line, brace-initialised
  `append({p, n})` or `append_int(v, base)`); convert them to `cat` when touching those files.
