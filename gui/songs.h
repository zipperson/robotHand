/* songs.h - song charts for the rhythm game.
 *
 * A chart is plain text: space separated tokens, each a note letter followed
 * by its length in beats. The five lanes are the notes C D E F G, one per
 * finger (thumb to pinky). R is a rest.
 *
 *   "E1 E1 F1 G1 R0.5 G0.5 F2"
 */
#ifndef SONGS_H
#define SONGS_H

#include "rhythm_logic.h"

#define SONG_MAX_NOTES 128

typedef struct {
    double beat;    /* when the note starts, in beats from the song start */
    int    lane;
} SongNote;

typedef struct {
    const char *name;
    int         bpm;
    const char *chart;
    SongNote    notes[SONG_MAX_NOTES];
    int         count;
} Song;

/* Parses a chart. Returns the number of notes, or -1 on a bad token, a
 * non-positive length, or if there are more than max notes. */
int          song_parse(const char *chart, SongNote *out, int max);

int          songs_count(void);
const Song  *songs_get(int index);     /* parsed on first use; NULL if bad */
long         song_beat_ms(const Song *s, double beat);

/* Feeds a song into the game a little ahead of time. */
typedef struct {
    const Song *song;
    int         next;           /* index of the next note to spawn */
    long        first_hit_ms;   /* game time of beat 0 */
} SongPlayer;

void song_player_init(SongPlayer *p, const Song *song, long first_hit_ms);
/* Spawns every note due before horizon_ms. Returns how many were spawned. */
int  song_player_fill(RhythmGame *g, SongPlayer *p, long horizon_ms);
/* 1 when every note has been spawned and none is still waiting to be hit. */
int  song_player_done(const RhythmGame *g, const SongPlayer *p);

#endif
