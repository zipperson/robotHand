/* Smoke test for the audio layer: loads the WAV files and plays each one.
 * Run with: make audio-smoke   (you should hear C D E F G, then a buzz) */
#include <stdio.h>
#include <windows.h>

#include "../gui/io.h"

int main(void)
{
    int loaded = audio_init(), i;

    printf("loaded %d of %d sounds\n", loaded, AUDIO_COUNT);
    if (loaded != AUDIO_COUNT) {
        printf("FAIL: missing sound files (run: python tools/gen_sounds.py)\n");
        audio_close();
        return 1;
    }

    for (i = 0; i < AUDIO_COUNT; i++) {
        audio_play(i);
        Sleep(350);
    }
    /* Overlap: a chord. */
    audio_play(0); audio_play(2); audio_play(4);
    Sleep(700);

    /* Replaying the same sound quickly must not fail or block. */
    for (i = 0; i < 5; i++) {
        audio_play(1);
        Sleep(60);
    }
    Sleep(500);

    audio_play(99);      /* out of range is ignored */
    audio_play(-1);
    audio_close();
    audio_play(0);       /* after close is ignored */
    printf("OK\n");
    return 0;
}
