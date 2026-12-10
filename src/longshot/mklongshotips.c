/* mklongshotips: appends Longshot-specific IPS32 records to the standard 1.1.1 .ips.
 *
 *   mklongshotips <in-1.1.1.ips> <out-longshot.ips>
 *
 * Appends (before EEOF):
 *   - NOP at main+0x10ADBCC (Program 137 MB boot memory-budget assertion)
 *   - 7 five-instruction direct-hook stubs at cave_start + 0x380 backed by BSS slots past trail_slot
 *   - bl redirects at main's call sites for nvnBootstrapLoader, 5x nn::hid::GetNpadStates, and nn::fs::Commit
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NSO_HEADER        0x100u
#define CAVE_START_1_1_1  0x3C46400u
#define CAVE_END_1_1_1    0x3C47000u
#define TRAIL_SLOT_1_1_1  0x4E9A4E0u
#define DIRECT_STUBS_OFF  0x380u
#define STUB_INSNS        5
#define STUB_SIZE         (STUB_INSNS * 4)
#define X16               16
#define NOP_INSN          0xD503201Fu
#define PROGRAM_BUDGET_BL 0x10ADBCCu

static uint32_t insn_b(uint32_t from, uint32_t to)
{
  return 0x14000000u | ((uint32_t)((int32_t)(to - from) >> 2) & 0x3FFFFFFu);
}

static uint32_t insn_bl(uint32_t from, uint32_t to)
{
  return 0x94000000u | ((uint32_t)((int32_t)(to - from) >> 2) & 0x3FFFFFFu);
}

static uint32_t insn_adrp(int rd, uint32_t from, uint32_t to)
{
  int32_t pages = (int32_t)((to & ~0xFFFu) - (from & ~0xFFFu)) >> 12;
  uint32_t immlo = (uint32_t)pages & 3u;
  uint32_t immhi = ((uint32_t)pages >> 2) & 0x7FFFFu;
  return 0x90000000u | (immlo << 29) | (immhi << 5) | (uint32_t)rd;
}

static uint32_t insn_ldr_x(int rt, int rn, uint32_t off)
{
  return 0xF9400000u | ((off / 8u) << 10) | ((uint32_t)rn << 5) | (uint32_t)rt;
}

static uint32_t insn_cbz_x(int rt, uint32_t from, uint32_t to)
{
  return 0xB4000000u | ((((uint32_t)((int32_t)(to - from) >> 2)) & 0x7FFFFu) << 5) | (uint32_t)rt;
}

static uint32_t insn_br(int rn)
{
  return 0xD61F0000u | ((uint32_t)rn << 5);
}

static void put_le32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

static void write_record(FILE *f, uint32_t main_off, const uint8_t *data, uint16_t len)
{
  uint32_t off = main_off + NSO_HEADER;
  uint8_t hdr[6] = { (uint8_t)(off >> 24), (uint8_t)(off >> 16), (uint8_t)(off >> 8), (uint8_t)off,
                     (uint8_t)(len >> 8), (uint8_t)len };
  fwrite(hdr, 1, 6, f);
  fwrite(data, 1, len, f);
}

struct direct_hook {
  uint32_t slot_index;
  uint32_t plt_off;
  uint32_t callers[4];
};

static const struct direct_hook hooks_1_1_1[] = {
  { 0, 0x3C42A90u, { 0x346BF88u, 0x346BF98u, 0x346BFB4u, 0 } }, /* nvnBootstrapLoader */
  { 1, 0x3C42800u, { 0x346966Cu, 0, 0, 0 } },                   /* NpadFullKeyState */
  { 2, 0x3C42830u, { 0x3469698u, 0, 0, 0 } },                   /* NpadHandheldState */
  { 3, 0x3C427F0u, { 0x34694F8u, 0, 0, 0 } },                   /* NpadJoyDualState */
  { 4, 0x3C42810u, { 0x3469524u, 0, 0, 0 } },                   /* NpadJoyLeftState */
  { 5, 0x3C42820u, { 0x3469550u, 0, 0, 0 } },                   /* NpadJoyRightState */
  { 6, 0x3C429B0u, { 0x0DE0438u, 0x0DE0930u, 0, 0 } },          /* nn::fs::Commit */
};

int main(int argc, char **argv)
{
  if (argc != 3) {
    fprintf(stderr, "usage: mklongshotips <in-1.1.1.ips> <out-longshot.ips>\n");
    return 1;
  }
  FILE *in = fopen(argv[1], "rb");
  if (!in) {
    perror(argv[1]);
    return 1;
  }
  if (fseek(in, 0, SEEK_END) != 0) {
    perror(argv[1]);
    fclose(in);
    return 1;
  }
  long sz = ftell(in);
  if (sz < 9 || fseek(in, 0, SEEK_SET) != 0) {
    fprintf(stderr, "mklongshotips: invalid input IPS32 file\n");
    fclose(in);
    return 1;
  }
  uint8_t *buf = malloc((size_t)sz);
  if (!buf || fread(buf, 1, (size_t)sz, in) != (size_t)sz) {
    fprintf(stderr, "mklongshotips: read failed\n");
    free(buf);
    fclose(in);
    return 1;
  }
  fclose(in);
  if (memcmp(buf, "IPS32", 5) != 0 || memcmp(buf + sz - 4, "EEOF", 4) != 0) {
    fprintf(stderr, "mklongshotips: %s is not a valid IPS32 file\n", argv[1]);
    free(buf);
    return 1;
  }

  FILE *out = fopen(argv[2], "wb");
  if (!out) {
    perror(argv[2]);
    free(buf);
    return 1;
  }
  /* copy all existing IPS32 records (everything before trailing EEOF) */
  fwrite(buf, 1, (size_t)(sz - 4), out);
  free(buf);

  uint8_t nop[4];
  put_le32(nop, NOP_INSN);
  write_record(out, PROGRAM_BUDGET_BL, nop, sizeof(nop));

  uint32_t at = CAVE_START_1_1_1 + DIRECT_STUBS_OFF;
  for (size_t i = 0; i < sizeof(hooks_1_1_1) / sizeof(*hooks_1_1_1); i++) {
    const struct direct_hook *h = &hooks_1_1_1[i];
    uint32_t slot = TRAIL_SLOT_1_1_1 + 8u * (h->slot_index + 1u);
    if (at + STUB_SIZE > CAVE_END_1_1_1) {
      fprintf(stderr, "mklongshotips: code cave overflow at stub %zu\n", i);
      fclose(out);
      return 1;
    }
    uint32_t code[STUB_INSNS] = {
      insn_adrp(X16, at, slot),
      insn_ldr_x(X16, X16, slot & 0xFFFu),
      insn_cbz_x(X16, at + 8u, at + 16u),
      insn_br(X16),
      insn_b(at + 16u, h->plt_off),
    };
    uint8_t stub[STUB_SIZE];
    for (int k = 0; k < STUB_INSNS; k++)
      put_le32(stub + 4 * k, code[k]);
    write_record(out, at, stub, sizeof(stub));

    for (int c = 0; c < 4 && h->callers[c]; c++) {
      uint8_t call_insn[4];
      put_le32(call_insn, insn_bl(h->callers[c], at));
      write_record(out, h->callers[c], call_insn, sizeof(call_insn));
    }
    at += STUB_SIZE;
  }

  fwrite("EEOF", 1, 4, out);
  if (fclose(out) != 0) {
    perror(argv[2]);
    return 1;
  }
  return 0;
}
