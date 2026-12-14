/* io.h - Windows-specific I/O (serial to Arduino, TCP server for vision).
 * Kept separate from main.c so windows.h and ncurses.h never meet. */
#ifndef IO_H
#define IO_H

#define NUM_FINGERS 5

/* Milliseconds since boot. */
unsigned long long io_millis(void);

/* Arduino serial. port is e.g. "COM3". Returns 0 on success, -1 on error. */
int  serial_open(const char *port);
int  serial_is_open(void);
/* Sends "S a b c d e\n" with angles 0..180. Returns 0 on success. */
int  serial_send_angles(const int angles[NUM_FINGERS]);
void serial_close(void);

/* Game sound effects (WAV files played through Windows MCI).
 * Sounds 0..4 are the lane notes, AUDIO_MISS is the miss buzz. */
#define AUDIO_MISS   5
#define AUDIO_COUNT  6
/* Looks for assets/sounds next to the program and opens what it finds.
 * Returns how many of the AUDIO_COUNT sounds loaded (0 means silent mode). */
int  audio_init(void);
void audio_play(int sound);      /* non-blocking; ignored if not loaded */
void audio_close(void);

/* Localhost TCP server the Python vision process connects to. */
int  net_start(unsigned short port);
/* Non-blocking. Returns 1 if a new "C a b c d e" frame arrived
 * (curl values 0..100 stored in curl), otherwise 0. */
int  net_poll(int curl[NUM_FINGERS]);
int  net_client_connected(void);
void net_stop(void);

#endif
