/* Watches and a log for tracing a map change that changes Link's age (agewatch.h).
 *
 * From the disassembly of 1.1.1 (v131072); not yet checked in game.
 *
 * How an exit picks the map (main+0x29BF380, the exit's work when Link touches its area): it takes the exit's
 * NextBancParamNameChild only if every one of these holds, and NextBancParamNameAdult otherwise:
 *   1. it runs on the scene manager's own thread, or the manager's thread check is off
 *      ([[main+0x4E97648] +0x490] bit 5 clear; the thread is [[scene manager +0x430] +0x18]);
 *   2. the scene manager has a current scene ([+0x1F0]);
 *   3. that scene has more than 15 components ([scene +0x50]);
 *   4. component 15 (ResidentActorMgr, [[scene +0x58] +0x78]) is there and is that class;
 *   5. Sequence_IsChildhood is true, or isn't found at all.
 * So a broken or half-made scene gives the adult map even when Link is a child. "exit age" works through the same
 * checks every frame. It doesn't do 1 (it would need the thread's TLS value; the log says whether the check is on)
 * or the class test in 4 (it only checks a component is there). */
#include "agewatch.h"

#include "gamedata.h"
#include "link.h"
#include "sys.h"
#include "z64hd.h"

#define GD_IS_CHILDHOOD 0xCEA220D3u   /* Sequence_IsChildhood (Bool, saved) */
#define GD_CONTROL_IN_EVENT 0x8C1BBE2Fu /* Sequence_ControlInEvent (Enum, not saved) */

/* the scene manager and its current scene, as safety.c reads them */
#define MGR_THREAD_FLAGS 0x490  /* u8; bit 5: the exit checks which thread it runs on */
#define MGR_THREAD_CHECK 0x20u
#define SCENE_CURRENT 0x1F0
#define SCENE_COUNT 0x50        /* u32 */
#define SCENE_COMPONENTS 0x58
#define ACTOR_MGR_ENTRY 15      /* ResidentActorMgr */

#define MEMORY_LOG_FRAMES (60 * GAME_FPS) /* the process's used memory goes to the log once a minute */
#define MB (1024.0 * 1024.0)
#define INFO_TOTAL_MEMORY 6
#define INFO_USED_MEMORY 7

typedef enum {
  EXIT_UNKNOWN,          /* the scene manager isn't known (1.0.0) or can't be read */
  EXIT_CHILD,
  EXIT_CHILD_NO_FIELD,   /* Sequence_IsChildhood not found: the exit takes the child map */
  EXIT_ADULT_FIELD,      /* Sequence_IsChildhood is false */
  EXIT_ADULT_NO_SCENE,
  EXIT_ADULT_FEW_PARTS,  /* the scene has 15 components or fewer */
  EXIT_ADULT_NO_ACTOR_MGR,
} exit_age_t;

static const char *const exit_age_words[] = {
  [EXIT_UNKNOWN] = "N/A",
  [EXIT_CHILD] = "child",
  [EXIT_CHILD_NO_FIELD] = "child (no age flag)",    /* not menu text */
  [EXIT_ADULT_FIELD] = "adult",
  [EXIT_ADULT_NO_SCENE] = "ADULT: no scene",        /* not menu text */
  [EXIT_ADULT_FEW_PARTS] = "ADULT: scene part-made", /* not menu text */
  [EXIT_ADULT_NO_ACTOR_MGR] = "ADULT: no actor mgr",  /* not menu text */
};

/* Sequence_ControlInEvent's values (GameDataList), matched by MurmurHash3 */
static const char *const control_names[] = {
  "Idle", "ResetGimmick", "BloodyMoon", "ChangeBancOnEvent", "MemoryShortageBloodyMoon", "ResetAIScheduleNpc",
};
#define N_CONTROL (int)(sizeof(control_names) / sizeof(*control_names))

static exit_age_t exit_age(uint32_t *parts, bool *thread_check)
{
  *parts = 0;
  *thread_check = false;
  if (!z64hd_game || !z64hd_game->scene_mgr_ptr)
    return EXIT_UNKNOWN;
  uintptr_t mgr = sys_ptr(MAIN(z64hd_game->scene_mgr_ptr));
  if (!mgr)
    return EXIT_UNKNOWN;
  uint32_t word;
  if (sys_read32(mgr + MGR_THREAD_FLAGS, &word)) /* little-endian: the byte is the low 8 bits */
    *thread_check = (word & MGR_THREAD_CHECK) != 0;
  uintptr_t scene = sys_ptr(mgr + SCENE_CURRENT);
  if (!scene)
    return EXIT_ADULT_NO_SCENE;
  if (!sys_read32(scene + SCENE_COUNT, parts))
    return EXIT_UNKNOWN;
  if ((int32_t)*parts <= ACTOR_MGR_ENTRY)
    return EXIT_ADULT_FEW_PARTS;
  uintptr_t components = sys_ptr(scene + SCENE_COMPONENTS);
  uintptr_t actor_mgr = components ? sys_ptr(components + ACTOR_MGR_ENTRY * sizeof(uintptr_t)) : 0;
  if (!actor_mgr || !sys_ptr(actor_mgr))
    return EXIT_ADULT_NO_ACTOR_MGR;
  bool child;
  if (!gd_get_bool(GD_IS_CHILDHOOD, &child))
    return EXIT_CHILD_NO_FIELD;
  return child ? EXIT_CHILD : EXIT_ADULT_FIELD;
}

static const char *control_name(uint32_t value)
{
  for (int i = 0; i < N_CONTROL; i++)
    if (murmur3(control_names[i]) == value)
      return control_names[i];
  return 0;
}

static void control_text(uint32_t value, bool known, char *buf, int len)
{
  const char *name = known ? control_name(value) : 0;
  if (name)
    snprintf(buf, len, "%s", name);
  else if (known)
    snprintf(buf, len, "0x%08x", (unsigned)value);
  else
    snprintf(buf, len, "-");
}

static void copy_text(char *dst, const char *src, int len)
{
  snprintf(dst, len, "%s", src ? src : "");
}

static bool same_text(const char *a, const char *b)
{
  for (;; a++, b++) {
    if (*a != *b)
      return false;
    if (!*a)
      return true;
  }
}

/* --- what was seen last frame ------------------------------------------------------------------ */

typedef struct {
  int age;                    /* 1 child, 0 adult, -1 unknown */
  char map[GD_STR_LEN];       /* Sequence_CurrentBanc */
  char next[GD_STR_LEN];      /* Sequence_ReservedNextBanc */
  char start[GD_STR_LEN];     /* Sequence_ReservedNextStartPosName */
  char event[GD_STR_LEN];     /* Sequence_ReservedBootEventName */
  bool control_known;
  uint32_t control;
  exit_age_t exit;
  uint32_t parts;
  bool thread_check;
  int paused;                 /* 1 the game's pause, 0 not, -1 unknown */
} state_t;

static const char thread_note[] = ", thread check on"; /* not menu text */
static state_t last;
static bool have_last;
/* the last map change reserved before the current one was cleared, for the map change line */
static char kept_next[GD_STR_LEN], kept_start[GD_STR_LEN], kept_event[GD_STR_LEN];
static uint32_t last_busy_control, last_busy_frame; /* the last Sequence_ControlInEvent that wasn't Idle */
static bool seen_busy;
static uint32_t memory_wait;

static void read_state(state_t *s)
{
  bool child;
  s->age = gd_get_bool(GD_IS_CHILDHOOD, &child) ? (child ? 1 : 0) : -1;
  copy_text(s->map, gd_get_str(GD_STR_MAP), sizeof(s->map));
  copy_text(s->next, gd_get_str(GD_STR_NEXT_MAP), sizeof(s->next));
  copy_text(s->start, gd_get_str(GD_STR_SPAWN), sizeof(s->start));
  copy_text(s->event, gd_get_str(GD_STR_EVENT), sizeof(s->event));
  s->control_known = gd_get_enum(GD_CONTROL_IN_EVENT, &s->control);
  s->exit = exit_age(&s->parts, &s->thread_check);
  bool is_pause;
  s->paused = gd_game_paused(&is_pause, 0) ? 1 : 0;
}

static const char *age_word(int age)
{
  return age == 1 ? "child" : age == 0 ? "adult" : "?"; /* not menu text */
}

/* "frame 1234 at (x, y, z)" for a log line */
static void where_text(char *buf, int len)
{
  vec3f_t pos;
  if (link_drawn_pos(&pos))
    snprintf(buf, len, "f%u (%.1f, %.1f, %.1f)", (unsigned)frame_counter(), (double)pos.x, (double)pos.y,
             (double)pos.z);
  else
    snprintf(buf, len, "f%u", (unsigned)frame_counter());
}

static void log_memory(void)
{
  uint64_t used, total;
  if (sys_get_info(INFO_USED_MEMORY, 0, &used) && sys_get_info(INFO_TOTAL_MEMORY, 0, &total))
    log_printf("agewatch: memory used %.1f of %.1f MB", (double)used / MB, (double)total / MB);
}

void agewatch_frame(void)
{
  if (memory_wait == 0) {
    log_memory();
    memory_wait = MEMORY_LOG_FRAMES;
  }
  memory_wait--;
  if (!gd_ready())
    return; /* loading: the fields may be half made; the next frame that can read them compares */
  state_t now;
  read_state(&now);
  /* keep the last map change reserved: the game clears it during the change, before the new map is named */
  if (now.next[0]) {
    copy_text(kept_next, now.next, sizeof(kept_next));
    copy_text(kept_start, now.start, sizeof(kept_start));
    copy_text(kept_event, now.event, sizeof(kept_event));
  }
  if (now.control_known && control_name(now.control) != control_names[0]) {
    last_busy_control = now.control;
    last_busy_frame = frame_counter();
    seen_busy = true;
  }
  if (!have_last) {
    char where[64];
    where_text(where, sizeof(where));
    log_printf("agewatch: start %s; map %s, age %s, exit age %s", where, now.map[0] ? now.map : "-",
               age_word(now.age), exit_age_words[now.exit]);
    last = now;
    have_last = true;
    return;
  }
  char where[64];
  where_text(where, sizeof(where));
  if (!same_text(now.map, last.map)) {
    log_printf("agewatch: MAP %s -> %s at %s; age %s -> %s", last.map[0] ? last.map : "-",
               now.map[0] ? now.map : "-", where, age_word(last.age), age_word(now.age));
    log_printf("agewatch:   last reserved %s @ %s, event %s; exit age before: %s (%u parts%s)",
               kept_next[0] ? kept_next : "-", kept_start[0] ? kept_start : "-", kept_event[0] ? kept_event : "-",
               exit_age_words[last.exit], (unsigned)last.parts, last.thread_check ? thread_note : "");
    kept_next[0] = kept_start[0] = kept_event[0] = 0;
  }
  if (now.age != last.age)
    log_printf("agewatch: AGE %s -> %s at %s; map %s; next %s", age_word(last.age), age_word(now.age), where,
               now.map[0] ? now.map : "-", now.next[0] ? now.next : "-");
  if (!same_text(now.next, last.next) || !same_text(now.start, last.start) || !same_text(now.event, last.event))
    log_printf("agewatch: reserved %s @ %s, event %s (was %s) at %s", now.next[0] ? now.next : "-",
               now.start[0] ? now.start : "-", now.event[0] ? now.event : "-", last.next[0] ? last.next : "-",
               where);
  if (now.control_known != last.control_known || now.control != last.control) {
    char a[32], b[32];
    control_text(last.control, last.control_known, a, sizeof(a));
    control_text(now.control, now.control_known, b, sizeof(b));
    log_printf("agewatch: control %s -> %s at %s", a, b, where);
  }
  if (now.exit != last.exit)
    log_printf("agewatch: exit age %s -> %s (%u parts%s) at %s", exit_age_words[last.exit],
               exit_age_words[now.exit], (unsigned)now.parts, now.thread_check ? thread_note : "", where);
  if (now.paused != last.paused)
    log_printf("agewatch: pause %s at %s", now.paused ? "on" : "off", where); /* not menu text */
  last = now;
}

/* --- the watches ----------------------------------------------------------------------------------- */

void agewatch_age_text(char *buf, int len)
{
  bool child;
  if (gd_get_bool(GD_IS_CHILDHOOD, &child))
    snprintf(buf, len, "%s", child ? "child" : "adult");
  else
    snprintf(buf, len, "N/A");
}

void agewatch_next_map_text(char *buf, int len)
{
  const char *next = gd_get_str(GD_STR_NEXT_MAP);
  const char *start = gd_get_str(GD_STR_SPAWN);
  const char *event = gd_get_str(GD_STR_EVENT);
  if (!next) {
    snprintf(buf, len, "N/A");
    return;
  }
  int used = snprintf(buf, len, "%s", next[0] ? next : "-");
  if (start && start[0] && used < len)
    used += snprintf(buf + used, len - used, " @%s", start);
  if (event && event[0] && used < len)
    snprintf(buf + used, len - used, " +%s", event);
}

void agewatch_exit_age_text(char *buf, int len)
{
  uint32_t parts;
  bool thread_check;
  exit_age_t age = exit_age(&parts, &thread_check);
  snprintf(buf, len, "%s", exit_age_words[age]);
}

void agewatch_control_text(char *buf, int len)
{
  uint32_t value;
  bool known = gd_get_enum(GD_CONTROL_IN_EVENT, &value);
  int used;
  char name[32];
  control_text(value, known, name, sizeof(name));
  used = snprintf(buf, len, "%s", name);
  if (seen_busy && used < len) {
    char busy[32];
    control_text(last_busy_control, true, busy, sizeof(busy));
    snprintf(buf + used, len - used, " (%s %us ago)", busy, /* not menu text */
             (unsigned)((frame_counter() - last_busy_frame) / GAME_FPS));
  }
}
