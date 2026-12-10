/* Longshot PC recompilation link-time shims (-Wl,--wrap=...).
 * Linked only into build/longshot/exefs/subsdk9 so src/ootgz/* stays untouched. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../ootgz/sdfs.h"
#include "../ootgz/swkbd.h"
#include "../ootgz/sys.h"
#include "../ootgz/z64hd.h"

/* --- string helper (no libc strcmp in lib/imports.txt) ------------------------------------- */

static bool str_eq(const char *a, const char *b)
{
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

/* --- 1. VAMM memory checks (hos_svc.c query_memory omits top-down MapPhysicalMemory regions) - */

#define LONGSHOT_VAMM_LO 0x7000000000ULL
#define LONGSHOT_VAMM_HI 0x8000000000ULL

bool __real_sys_mapped(uintptr_t addr, size_t size, uint32_t perm);

bool __wrap_sys_mapped(uintptr_t addr, size_t size, uint32_t perm)
{
  if (addr >= LONGSHOT_VAMM_LO && addr + size >= addr && addr + size <= LONGSHOT_VAMM_HI && !(perm & SYS_PERM_X))
    return true;
  return __real_sys_mapped(addr, size, perm);
}

uintptr_t __wrap_sys_ptr(uintptr_t addr)
{
  if ((addr & 7) || !__wrap_sys_mapped(addr, 8, SYS_PERM_R))
    return 0;
  return *(volatile uintptr_t *)addr;
}

bool __wrap_sys_read32(uintptr_t addr, uint32_t *out)
{
  if ((addr & 3) || !__wrap_sys_mapped(addr, 4, SYS_PERM_R))
    return false;
  *out = *(volatile uint32_t *)addr;
  return true;
}

/* --- 2. Direct-hook BSS slots (Longshot lowers main's PLT stubs to static tail calls) ------ */

static const char *const direct_hook_names[] = {
  "nvnBootstrapLoader",
  "_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj",
  "_ZN2nn3hid13GetNpadStatesEPNS0_17NpadHandheldStateEiRKj",
  "_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyDualStateEiRKj",
  "_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyLeftStateEiRKj",
  "_ZN2nn3hid13GetNpadStatesEPNS0_17NpadJoyRightStateEiRKj",
  "_ZN2nn2fs6CommitEPKc",
};

const char *__real_got_hook(uintptr_t module, const char *name, void *replacement, void *function, void **next);

const char *__wrap_got_hook(uintptr_t module, const char *name, void *replacement, void *function, void **next)
{
  if (z64hd_game && z64hd_game->trail_slot && name) {
    for (unsigned i = 0; i < sizeof(direct_hook_names) / sizeof(*direct_hook_names); i++) {
      if (str_eq(name, direct_hook_names[i])) {
        uintptr_t slot = z64hd_main + z64hd_game->trail_slot + 8u * (i + 1u);
        if (!__wrap_sys_mapped(slot, sizeof(uintptr_t), SYS_PERM_R | SYS_PERM_W))
          return "direct hook slot in main's bss is unavailable";
        if (next)
          *next = function;
        *(volatile uintptr_t *)slot = (uintptr_t)replacement;
        return 0;
      }
    }
  }
  return __real_got_hook(module, name, replacement, function, next);
}

/* --- 3. Cache-storage SD mount (Longshot does not HLE MountSdCard or sm: IPC) -------------- */

__attribute__((weak)) nn_result_t ls_fs_create_cache_storage(int index, int64_t size, int64_t journal)
  __asm__("_ZN2nn2fs18CreateCacheStorageEill");
__attribute__((weak)) nn_result_t ls_fs_mount_cache_storage(const char *name, int index)
  __asm__("_ZN2nn2fs17MountCacheStorageEPKci");

static bool sd_mounted;

bool __wrap_sdfs_mount(void)
{
  if (sd_mounted)
    return true;
  if (ls_fs_create_cache_storage)
    ls_fs_create_cache_storage(0, 0, 0);
  if (ls_fs_mount_cache_storage && ls_fs_mount_cache_storage(SD_MOUNT, 0) == 0) {
    sd_mounted = true;
    log_printf("settings: SD mounted through cache storage");
    return true;
  }
  return false;
}

/* --- 4. Software keyboard (nn::swkbd is not HLE'd; use sloperinaGZ's built-in OSK) --------- */

int __wrap_swkbd_ask(const char *header, const char *initial, int max, char *out, int out_len)
{
  (void)header;
  (void)initial;
  (void)max;
  (void)out;
  (void)out_len;
  return SWKBD_UNAVAILABLE;
}

/* --- 5. HID detail:: -> public GetNpadStates + virtual stick-direction bits 16-23 ---------- */

typedef struct {
  int64_t  sampling_number;
  uint64_t buttons;
  int32_t  lx, ly, rx, ry;
  uint32_t attributes;
} ls_npad_state_t;

#define LS_NPAD_STATE_SIZE 0x28

int ls_hid_public_fullkey(void *, int, const uint32_t *)
  __asm__("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj");
int ls_hid_public_handheld(void *, int, const uint32_t *)
  __asm__("_ZN2nn3hid13GetNpadStatesEPNS0_17NpadHandheldStateEiRKj");
int ls_hid_public_joydual(void *, int, const uint32_t *)
  __asm__("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyDualStateEiRKj");

static void read_public_hid(int (*fn)(void *, int, const uint32_t *),
                            int *out_count, void *out, int count, const uint32_t *id)
{
  int n = fn(out, count, id);
  *out_count = n;
  const int32_t thresh = 0x4000;
  for (int i = 0; i < n && i < count; i++) {
    ls_npad_state_t *s = (ls_npad_state_t *)((char *)out + i * LS_NPAD_STATE_SIZE);
    if (s->lx < -thresh) s->buttons |= 1ull << 16; /* ls-left */
    if (s->ly >  thresh) s->buttons |= 1ull << 17; /* ls-up */
    if (s->lx >  thresh) s->buttons |= 1ull << 18; /* ls-right */
    if (s->ly < -thresh) s->buttons |= 1ull << 19; /* ls-down */
    if (s->rx < -thresh) s->buttons |= 1ull << 20; /* rs-left */
    if (s->ry >  thresh) s->buttons |= 1ull << 21; /* rs-up */
    if (s->rx >  thresh) s->buttons |= 1ull << 22; /* rs-right */
    if (s->ry < -thresh) s->buttons |= 1ull << 23; /* rs-down */
  }
}

void __wrap__ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadFullKeyStateEiRKj(
    int *out_count, void *out, int count, const uint32_t *id)
{
  read_public_hid(ls_hid_public_fullkey, out_count, out, count, id);
}

void __wrap__ZN2nn3hid6detail13GetNpadStatesEPiPNS0_17NpadHandheldStateEiRKj(
    int *out_count, void *out, int count, const uint32_t *id)
{
  read_public_hid(ls_hid_public_handheld, out_count, out, count, id);
}

void __wrap__ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadJoyDualStateEiRKj(
    int *out_count, void *out, int count, const uint32_t *id)
{
  read_public_hid(ls_hid_public_joydual, out_count, out, count, id);
}
