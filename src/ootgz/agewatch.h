/* Watches for tracing a map change that changes Link's age (the "adult on Death Mountain Trail" report).
 * Read-only: nothing here writes to the game.
 *
 * Shown as watches:
 *   age         Sequence_IsChildhood: child or adult
 *   next map    the map change waiting to happen: Sequence_ReservedNextBanc @ ReservedNextStartPosName, and the
 *               arrival event (ReservedBootEventName); "-" when none is reserved
 *   exit age    the age an exit (a loading zone) would pick if Link touched one now, and why (see agewatch.c)
 *   control     Sequence_ControlInEvent (Idle, ResetGimmick, MemoryShortageBloodyMoon ...), and the last value that
 *               wasn't Idle with how long ago it was
 *
 * Every change of these, of the current map (Sequence_CurrentBanc) and of the game's pause, is also written to
 * sloperinaGZ/log.txt with the frame, the time and Link's position, whether the watches are shown or not. A map
 * change line also gives the age before and after, what was reserved just before it and the exit age the frame
 * before it. */
#ifndef AGEWATCH_H
#define AGEWATCH_H

/* once per frame, on the game's thread: notes and logs the changes */
void agewatch_frame(void);

void agewatch_age_text(char *buf, int len);
void agewatch_next_map_text(char *buf, int len);
void agewatch_exit_age_text(char *buf, int len);
void agewatch_control_text(char *buf, int len);

#endif
