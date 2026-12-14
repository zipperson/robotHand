#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "songs.h"

/* Both melodies are public domain and fit in the five notes C D E F G. */
#define ODE_A  "E1 E1 F1 G1 G1 F1 E1 D1 C1 C1 D1 E1 E1.5 D0.5 D2 "
#define ODE_A2 "E1 E1 F1 G1 G1 F1 E1 D1 C1 C1 D1 E1 D1.5 C0.5 C2 "
#define ODE_B  "D1 D1 E1 C1 D1 E0.5 F0.5 E1 C1 D1 E0.5 F0.5 E1 D1 C1 D1 C2 "

static Song SONGS[] = {
    { "Ode to Joy", 90, ODE_A ODE_A2 ODE_B ODE_A2, {{0, 0}}, -1 },
    { "Mary Had a Little Lamb", 100,
      "E1 D1 C1 D1 E1 E1 E2 D1 D1 D2 E1 G1 G2 "
      "E1 D1 C1 D1 E1 E1 E1 E1 D1 D1 E1 D1 C2",
      {{0, 0}}, -1 },
};

#define NUM_SONGS ((int)(sizeof SONGS / sizeof SONGS[0]))

int song_parse(const char *chart, SongNote *out, int max)
{
    const char *p = chart;
    double beat = 0.0;
    int count = 0;

    while (*p) {
        char letter;
        char *end;
        double len;
        int lane;

        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            p++;
        if (!*p)
            break;

        letter = *p++;
        switch (letter) {
        case 'C': lane = 0;  break;
        case 'D': lane = 1;  break;
        case 'E': lane = 2;  break;
        case 'F': lane = 3;  break;
        case 'G': lane = 4;  break;
        case 'R': lane = -1; break;
        default:  return -1;
        }

        if (*p == ' ' || *p == '\0' || *p == '\t' || *p == '\n' || *p == '\r') {
            len = 1.0;                      /* no length given */
        } else {
            len = strtod(p, &end);
            if (end == p || len <= 0.0)
                return -1;
            if (*end && *end != ' ' && *end != '\t' && *end != '\n' && *end != '\r')
                return -1;                  /* junk after the number */
            p = end;
        }

        if (lane >= 0) {
            if (count >= max)
                return -1;
            out[count].beat = beat;
            out[count].lane = lane;
            count++;
        }
        beat += len;
    }
    return count;
}

int songs_count(void)
{
    return NUM_SONGS;
}

const Song *songs_get(int index)
{
    Song *s;
    if (index < 0 || index >= NUM_SONGS)
        return NULL;
    s = &SONGS[index];
    if (s->count < 0)
        s->count = song_parse(s->chart, s->notes, SONG_MAX_NOTES);
    return s->count > 0 ? s : NULL;
}

long song_beat_ms(const Song *s, double beat)
{
    return (long)floor(beat * 60000.0 / s->bpm + 0.5);
}

void song_player_init(SongPlayer *p, const Song *song, long first_hit_ms)
{
    p->song = song;
    p->next = 0;
    p->first_hit_ms = first_hit_ms;
}

int song_player_fill(RhythmGame *g, SongPlayer *p, long horizon_ms)
{
    int spawned = 0;
    while (p->next < p->song->count) {
        const SongNote *n = &p->song->notes[p->next];
        long hit = p->first_hit_ms + song_beat_ms(p->song, n->beat);
        if (hit > horizon_ms)
            break;
        if (rl_spawn(g, n->lane, hit) < 0)
            break;                          /* table full, retry next frame */
        p->next++;
        spawned++;
    }
    return spawned;
}

int song_player_done(const RhythmGame *g, const SongPlayer *p)
{
    int i;
    if (p->next < p->song->count)
        return 0;
    for (i = 0; i < RL_MAX_TILES; i++)
        if (g->tiles[i].state == TILE_ACTIVE)
            return 0;
    return 1;
}
