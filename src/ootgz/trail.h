/* Cucco teleport trail (trail.c): Link's path through the physics substeps of a Cucco's teleport (its drowning's
 * respawn, with Link holding it), drawn with the air walls' lines (airwall.c) until the next one. Switched on per
 * Cucco in the actor browser (its options). */
#ifndef TRAIL_H
#define TRAIL_H

#include <stdbool.h>
#include <stdint.h>

#include "airwall.h"

/* whether this game and patch have the trail's hook (1.0.0 and 1.1.1, patch v7) */
bool trail_available(void);
/* module init, after the frame hook is installed: checks the patch's trail stub and slot */
void trail_init(void);

/* each Cucco's own switch (debug > actors > browse, its options): its teleports' trails recorded and drawn; kept
 * across memfile loads (found again by its Banc InstanceId), forgotten when it goes */
bool trail_own(uintptr_t actor);
void trail_toggle(uintptr_t actor);

/* game thread, once a frame, before airwall_frame */
void trail_frame(void);
bool trail_active(void);
/* game thread: the trail's lines (from, to) and colours (AW_TRAIL_*); how many */
#define TRAIL_MAX_LINES 512
int trail_lines(float ends[][2][3], uint8_t colours[], int max);
/* game thread: the bounces' filled discs (AW_TRAIL_BOUNCE); how many faces */
#define TRAIL_MAX_FACES 384
int trail_faces(aw_face_t *faces, int max);

#endif
