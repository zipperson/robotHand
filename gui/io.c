#include <winsock2.h>
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "io.h"

/* ---------- time ---------- */

unsigned long long io_millis(void)
{
    return (unsigned long long)GetTickCount64();
}

/* ---------- serial ---------- */

static HANDLE g_serial = INVALID_HANDLE_VALUE;

int serial_open(const char *port)
{
    char path[64];
    DCB dcb;
    COMMTIMEOUTS to;

    snprintf(path, sizeof path, "\\\\.\\%s", port);
    g_serial = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_serial == INVALID_HANDLE_VALUE)
        return -1;

    memset(&dcb, 0, sizeof dcb);
    dcb.DCBlength = sizeof dcb;
    if (!GetCommState(g_serial, &dcb)) {
        serial_close();
        return -1;
    }
    dcb.BaudRate = CBR_115200;
    dcb.ByteSize = 8;
    dcb.Parity   = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    if (!SetCommState(g_serial, &dcb)) {
        serial_close();
        return -1;
    }

    memset(&to, 0, sizeof to);
    to.WriteTotalTimeoutConstant = 50;
    to.ReadTotalTimeoutConstant  = 1;
    SetCommTimeouts(g_serial, &to);

    /* Opening the port resets most Arduinos (DTR); wait for the bootloader. */
    Sleep(2000);
    PurgeComm(g_serial, PURGE_RXCLEAR | PURGE_TXCLEAR);
    return 0;
}

int serial_is_open(void)
{
    return g_serial != INVALID_HANDLE_VALUE;
}

int serial_send_angles(const int a[NUM_FINGERS])
{
    char buf[64];
    DWORD written = 0;
    int n;

    if (g_serial == INVALID_HANDLE_VALUE)
        return -1;
    n = snprintf(buf, sizeof buf, "S %d %d %d %d %d\n",
                 a[0], a[1], a[2], a[3], a[4]);
    if (!WriteFile(g_serial, buf, (DWORD)n, &written, NULL) || (int)written != n)
        return -1;
    return 0;
}

void serial_close(void)
{
    if (g_serial != INVALID_HANDLE_VALUE) {
        CloseHandle(g_serial);
        g_serial = INVALID_HANDLE_VALUE;
    }
}

/* ---------- audio (MCI) ---------- */

/* One MCI alias per sound, so different notes can play at the same time. */
static const char *SOUND_FILES[AUDIO_COUNT] = {
    "lane0.wav", "lane1.wav", "lane2.wav", "lane3.wav", "lane4.wav", "miss.wav"
};
static int g_sound_open[AUDIO_COUNT];

static int file_exists(const char *path)
{
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

/* Finds the sounds folder: next to the program's parent folder (gui\..),
 * next to the program, or under the current directory. */
static int find_sounds_dir(char *out, size_t size)
{
    char exe[MAX_PATH], cand[MAX_PATH + 32], file[MAX_PATH + 64], *slash;
    const char *suffix[] = { "\\..\\assets\\sounds", "\\assets\\sounds" };
    size_t i;

    if (GetModuleFileNameA(NULL, exe, sizeof exe) > 0) {
        slash = strrchr(exe, '\\');
        if (slash)
            *slash = '\0';
        for (i = 0; i < sizeof suffix / sizeof suffix[0]; i++) {
            snprintf(cand, sizeof cand, "%s%s", exe, suffix[i]);
            snprintf(file, sizeof file, "%s\\%s", cand, SOUND_FILES[0]);
            if (file_exists(file) && GetFullPathNameA(cand, (DWORD)size, out, NULL))
                return 1;
        }
    }
    if (file_exists("assets\\sounds\\lane0.wav") &&
        GetFullPathNameA("assets\\sounds", (DWORD)size, out, NULL))
        return 1;
    return 0;
}

int audio_init(void)
{
    char dir[MAX_PATH], cmd[MAX_PATH + 64];
    int i, loaded = 0;

    audio_close();
    if (!find_sounds_dir(dir, sizeof dir))
        return 0;
    for (i = 0; i < AUDIO_COUNT; i++) {
        snprintf(cmd, sizeof cmd, "open \"%s\\%s\" type waveaudio alias rhy%d",
                 dir, SOUND_FILES[i], i);
        if (mciSendStringA(cmd, NULL, 0, NULL) == 0) {
            g_sound_open[i] = 1;
            loaded++;
        }
    }
    return loaded;
}

void audio_play(int sound)
{
    char cmd[48];
    if (sound < 0 || sound >= AUDIO_COUNT || !g_sound_open[sound])
        return;
    snprintf(cmd, sizeof cmd, "seek rhy%d to start", sound);
    mciSendStringA(cmd, NULL, 0, NULL);
    snprintf(cmd, sizeof cmd, "play rhy%d", sound);   /* no "wait": returns at once */
    mciSendStringA(cmd, NULL, 0, NULL);
}

void audio_close(void)
{
    char cmd[32];
    int i;
    for (i = 0; i < AUDIO_COUNT; i++) {
        if (g_sound_open[i]) {
            snprintf(cmd, sizeof cmd, "close rhy%d", i);
            mciSendStringA(cmd, NULL, 0, NULL);
            g_sound_open[i] = 0;
        }
    }
}

/* ---------- TCP server ---------- */

static SOCKET g_listen = INVALID_SOCKET;
static SOCKET g_client = INVALID_SOCKET;
static int    g_wsa_ok = 0;
static char   g_rx[512];
static int    g_rx_len = 0;

static void set_nonblocking(SOCKET s)
{
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
}

static void drop_client(void)
{
    if (g_client != INVALID_SOCKET) {
        closesocket(g_client);
        g_client = INVALID_SOCKET;
    }
    g_rx_len = 0;
}

int net_start(unsigned short port)
{
    WSADATA wsa;
    struct sockaddr_in addr;
    BOOL reuse = TRUE;

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return -1;
    g_wsa_ok = 1;

    g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listen == INVALID_SOCKET)
        return -1;
    setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof reuse);

    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* localhost only */

    if (bind(g_listen, (struct sockaddr *)&addr, sizeof addr) == SOCKET_ERROR ||
        listen(g_listen, 1) == SOCKET_ERROR) {
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        return -1;
    }
    set_nonblocking(g_listen);
    return 0;
}

/* Parse one line; returns 1 and fills curl on a valid "C a b c d e". */
static int parse_line(const char *line, int curl[NUM_FINGERS])
{
    int v[NUM_FINGERS], i;
    char *end;
    const char *p = line;

    if (p[0] != 'C' || p[1] != ' ')
        return 0;
    p += 2;
    for (i = 0; i < NUM_FINGERS; i++) {
        long x = strtol(p, &end, 10);
        if (end == p)
            return 0;
        if (x < 0) x = 0;
        if (x > 100) x = 100;
        v[i] = (int)x;
        p = end;
    }
    memcpy(curl, v, sizeof v);
    return 1;
}

int net_poll(int curl[NUM_FINGERS])
{
    int got = 0;

    if (g_listen == INVALID_SOCKET)
        return 0;

    if (g_client == INVALID_SOCKET) {
        SOCKET c = accept(g_listen, NULL, NULL);
        if (c != INVALID_SOCKET) {
            g_client = c;
            set_nonblocking(g_client);
            g_rx_len = 0;
        }
        return 0;
    }

    for (;;) {
        int n = recv(g_client, g_rx + g_rx_len,
                     (int)sizeof g_rx - g_rx_len - 1, 0);
        if (n > 0) {
            char *nl;
            g_rx_len += n;
            g_rx[g_rx_len] = '\0';
            while ((nl = memchr(g_rx, '\n', (size_t)g_rx_len)) != NULL) {
                *nl = '\0';
                if (parse_line(g_rx, curl))
                    got = 1;
                g_rx_len -= (int)(nl - g_rx) + 1;
                memmove(g_rx, nl + 1, (size_t)g_rx_len);
            }
            if (g_rx_len >= (int)sizeof g_rx - 1)
                g_rx_len = 0; /* garbage without newline; resync */
        } else if (n == 0) {
            drop_client();
            break;
        } else {
            if (WSAGetLastError() != WSAEWOULDBLOCK)
                drop_client();
            break;
        }
    }
    return got;
}

int net_client_connected(void)
{
    return g_client != INVALID_SOCKET;
}

void net_stop(void)
{
    drop_client();
    if (g_listen != INVALID_SOCKET) {
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
    }
    if (g_wsa_ok) {
        WSACleanup();
        g_wsa_ok = 0;
    }
}
