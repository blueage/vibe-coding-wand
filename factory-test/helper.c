/*
 * TR205 factory self-test companion daemon.
 *
 * Pure C, statically linked (musl) so it runs on TR205 Buildroot glibc 2.29.
 * Provides a localhost WebSocket JSON API for FactoryTest.qml:
 *   - hardware keys (/dev/input/event0, event2): power, vol+, vol-
 *   - camera-side microswitch (/dev/input/event3 KEY_CAMERA)
 *   - camera fill LED (/sys/class/leds/camera-led/brightness)
 *   - OV7251 / rkisp1 V4L2 preview (/dev/video0, fallback /dev/video1)
 *   - microphone level + loopback playback (arecord/aplay, RK817 codec)
 *   - speaker test tone
 *
 * Build: musl-gcc -static -O2 -pthread -idirafter /usr/include helper.c -o factorytestd
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <linux/videodev2.h>
#include <time.h>
#include <unistd.h>

#define WS_PORT 18770
#define LED_PATH "/sys/class/leds/camera-led/brightness"
#define CAM_BMP_A "/tmp/factorytest_cam_a.bmp"
#define CAM_BMP_B "/tmp/factorytest_cam_b.bmp"
#define TONE_WAV "/tmp/factorytest_tone.wav"
#define MIC_WAV "/tmp/factorytest_mic.wav"
#define ADP_ON_FILE "/tmp/factorytest_adb_on"

#define OUT_W 160
#define OUT_H 120
#define MIC_RATE 16000
#define MIC_RING_SAMPLES (MIC_RATE * 3)

static volatile int g_stop = 0;
static int g_led_brightness = 0;

#define WS_MAX_CLIENTS 4
static pthread_mutex_t g_ws_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_ws_clients[WS_MAX_CLIENTS] = { -1, -1, -1, -1 };

static void ws_send_text(const char *msg);

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
    /* async-signal-safe emergency LED off */
    int fd = open(LED_PATH, O_WRONLY);
    if (fd >= 0) {
        const char *z = "0\n";
        ssize_t r = write(fd, z, 2);
        (void)r;
        close(fd);
    }
}

/* ------------------------------------------------------------------ */
/* Small utilities                                                     */
/* ------------------------------------------------------------------ */

static void led_set(int v) {
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    char buf[16];
    int n = snprintf(buf, sizeof(buf), "%d\n", v);
    int fd = open(LED_PATH, O_WRONLY);
    if (fd >= 0) {
        ssize_t r = write(fd, buf, (size_t)n);
        (void)r;
        close(fd);
    }
    g_led_brightness = v;
}

static void close_extra_fds(void) {
    long max = sysconf(_SC_OPEN_MAX);
    if (max < 0 || max > 4096) max = 4096;
    for (int fd = 3; fd < max; fd++) close(fd);
}

static int run_cmd(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            dup2(dn, 0);
            dup2(dn, 1);
            dup2(dn, 2);
            if (dn > 2) close(dn);
        }
        close_extra_fds();
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return -1;
}

static void mixer_capture_mic(void) {
    char *argv[] = { "amixer", "-c", "0", "cset", "numid=2", "1", NULL };
    run_cmd(argv);
}

static void mixer_playback_spk(void) {
    char *argv1[] = { "amixer", "-c", "0", "cset", "numid=1", "2", NULL };
    run_cmd(argv1);
    char *argv2[] = { "amixer", "-c", "0", "cset", "numid=3", "90,90", NULL };
    run_cmd(argv2);
}

static void broadcastf(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ws_send_text(buf);
}

/* ------------------------------------------------------------------ */
/* File helpers, JSON escape, subprocess capture                       */
/* ------------------------------------------------------------------ */

static int read_file_str(const char *path, char *out, size_t outsz) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    if (!fgets(out, (int)outsz, f)) { fclose(f); return -1; }
    fclose(f);
    size_t n = strlen(out);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' ||
                     out[n - 1] == ' ' || out[n - 1] == '\t')) {
        out[--n] = 0;
    }
    return 0;
}

static long read_file_long(const char *path) {
    char b[64];
    if (read_file_str(path, b, sizeof(b)) < 0) return -999999;
    char *end = NULL;
    long v = strtol(b, &end, 10);
    if (end == b) return -999999;
    return v;
}

static int write_file_str(const char *path, const char *s) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    ssize_t r = write(fd, s, strlen(s));
    close(fd);
    return r < 0 ? -1 : 0;
}

static size_t jappend_esc(char *dst, size_t cap, size_t pos, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (pos + 8 >= cap) break;
        if (*p == '"' || *p == '\\') {
            dst[pos++] = '\\'; dst[pos++] = (char)*p;
        } else if (*p == '\n') {
            dst[pos++] = '\\'; dst[pos++] = 'n';
        } else if (*p == '\r') {
            dst[pos++] = '\\'; dst[pos++] = 'r';
        } else if (*p == '\t') {
            dst[pos++] = '\\'; dst[pos++] = 't';
        } else if (*p < 0x20) {
            pos += (size_t)snprintf(dst + pos, cap - pos, "\\u%04x", *p);
        } else {
            dst[pos++] = (char)*p;
        }
    }
    if (pos < cap) dst[pos] = 0;
    return pos;
}

static size_t jappend_quoted(char *dst, size_t cap, size_t pos, const char *s) {
    if (pos + 1 < cap) dst[pos++] = '"';
    pos = jappend_esc(dst, cap, pos, s);
    if (pos + 1 < cap) dst[pos++] = '"';
    if (pos < cap) dst[pos] = 0;
    return pos;
}

static int run_capture(char *const argv[], char *out, size_t outsz, int timeout_ms) {
    int pfd[2];
    if (pipe(pfd) < 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]); close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        setsid();
        close(pfd[0]);
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        if (pfd[1] > 2) close(pfd[1]);
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) { dup2(dn, 0); if (dn > 2) close(dn); }
        close_extra_fds();
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    int fl = fcntl(pfd[0], F_GETFL, 0);
    fcntl(pfd[0], F_SETFL, fl | O_NONBLOCK);

    size_t used = 0;
    if (out && outsz) out[0] = 0;
    long long deadline = now_ms() + timeout_ms;
    int killed = 0, exited = 0, eof = 0, st = 0;

    while (!eof && !g_stop) {
        if (!killed && now_ms() >= deadline) {
            kill(pid, SIGKILL);
            killed = 1;
        }
        struct pollfd p = { pfd[0], POLLIN, 0 };
        int rc = poll(&p, 1, 50);
        if (rc > 0) {
            char buf[512];
            ssize_t n;
            while ((n = read(pfd[0], buf, sizeof(buf))) > 0) {
                if (out && outsz > 1) {
                    size_t avail = outsz - 1 - used;
                    size_t take = (size_t)n < avail ? (size_t)n : avail;
                    if (take > 0) {
                        memcpy(out + used, buf, take);
                        used += take;
                        out[used] = 0;
                    }
                }
            }
            if (n == 0) eof = 1;
        }
        if (!exited) {
            pid_t r = waitpid(pid, &st, WNOHANG);
            if (r == pid) exited = 1;
        }
        if (killed && exited && !eof) {
            char buf[512];
            ssize_t n;
            while ((n = read(pfd[0], buf, sizeof(buf))) > 0) {
                if (out && outsz > 1) {
                    size_t avail = outsz - 1 - used;
                    size_t take = (size_t)n < avail ? (size_t)n : avail;
                    if (take > 0) {
                        memcpy(out + used, buf, take);
                        used += take;
                        out[used] = 0;
                    }
                }
            }
            eof = 1;
        }
    }
    close(pfd[0]);
    if (!exited) {
        if (g_stop) kill(pid, SIGKILL);
        waitpid(pid, &st, 0);
    }
    if (killed) return -2;
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return -1;
}

static int spawn_background(char *const argv[], const char *log_path) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        setsid();
        pid_t p2 = fork();
        if (p2 != 0) _exit(0);
        int fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            if (fd > 2) close(fd);
        }
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) { dup2(dn, 0); if (dn > 2) close(dn); }
        close_extra_fds();
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return 0;
}

/* ------------------------------------------------------------------ */
/* SHA-1 + Base64 (for RFC 6455 WebSocket handshake)                   */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t h[5];
    uint64_t bits;
    uint8_t buf[64];
    size_t len;
} sha1_ctx;

static uint32_t rol32(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }

static void sha1_block(sha1_ctx *c, const uint8_t *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 80; i++) {
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = c->h[0], b = c->h[1], d = c->h[2], e = c->h[3], f = c->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t k, g;
        if (i < 20) { g = (b & d) | ((~b) & e); k = 0x5A827999u; }
        else if (i < 40) { g = b ^ d ^ e; k = 0x6ED9EBA1u; }
        else if (i < 60) { g = (b & d) | (b & e) | (d & e); k = 0x8F1BBCDCu; }
        else { g = b ^ d ^ e; k = 0xCA62C1D6u; }
        uint32_t t = rol32(a, 5) + g + f + k + w[i];
        f = e; e = d; d = rol32(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += d; c->h[3] += e; c->h[4] += f;
}

static void sha1_init(sha1_ctx *c) {
    c->h[0] = 0x67452301u; c->h[1] = 0xEFCDAB89u; c->h[2] = 0x98BADCFEu;
    c->h[3] = 0x10325476u; c->h[4] = 0xC3D2E1F0u;
    c->bits = 0; c->len = 0;
}

static void sha1_update(sha1_ctx *c, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    c->bits += (uint64_t)n * 8;
    while (n > 0) {
        size_t take = 64 - c->len;
        if (take > n) take = n;
        memcpy(c->buf + c->len, p, take);
        c->len += take; p += take; n -= take;
        if (c->len == 64) { sha1_block(c, c->buf); c->len = 0; }
    }
}

static void sha1_final(sha1_ctx *c, uint8_t out[20]) {
    uint64_t bits = c->bits;
    uint8_t pad = 0x80;
    sha1_update(c, &pad, 1);
    uint8_t zero = 0;
    while (c->len != 56) sha1_update(c, &zero, 1);
    uint8_t be[8];
    for (int i = 0; i < 8; i++) be[i] = (uint8_t)(bits >> (56 - i * 8));
    /* sha1_update modifies bits, but we already saved it */
    c->bits = 0;
    sha1_update(c, be, 8);
    for (int i = 0; i < 5; i++) {
        out[i * 4] = (uint8_t)(c->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)c->h[i];
    }
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void base64_encode(const uint8_t *in, size_t n, char *out) {
    size_t i = 0, o = 0;
    while (i + 3 <= n) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = B64[(v >> 6) & 63];
        out[o++] = B64[v & 63];
        i += 3;
    }
    if (i < n) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) v |= (uint32_t)in[i + 1] << 8;
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = (i + 1 < n) ? B64[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = 0;
}

/* ------------------------------------------------------------------ */
/* Minimal WebSocket server                                            */
/* ------------------------------------------------------------------ */

static int send_all_fd(int fd, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    while (n > 0) {
        ssize_t r = send(fd, p, n, MSG_NOSIGNAL);
        if (r > 0) { p += r; n -= (size_t)r; }
        else if (r < 0 && errno == EINTR) continue;
        else return -1;
    }
    return 0;
}

static void ws_send_text(const char *msg) {
    size_t len = strlen(msg);
    uint8_t hdr[10];
    size_t hlen;
    hdr[0] = 0x81; /* FIN + text */
    if (len <= 125) {
        hdr[1] = (uint8_t)len;
        hlen = 2;
    } else if (len <= 65535) {
        hdr[1] = 126;
        hdr[2] = (uint8_t)(len >> 8);
        hdr[3] = (uint8_t)(len & 0xFF);
        hlen = 4;
    } else {
        return;
    }
    pthread_mutex_lock(&g_ws_mu);
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        int fd = g_ws_clients[i];
        if (fd < 0) continue;
        if (send_all_fd(fd, hdr, hlen) < 0 || send_all_fd(fd, msg, len) < 0) {
            shutdown(fd, SHUT_RDWR);
            g_ws_clients[i] = -1;
        }
    }
    pthread_mutex_unlock(&g_ws_mu);
}

static int recv_exact(int fd, uint8_t *buf, size_t n) {
    size_t got = 0;
    while (got < n) {
        if (g_stop) return -1;
        ssize_t r = recv(fd, buf + got, n - got, 0);
        if (r > 0) got += (size_t)r;
        else if (r == 0) return -1;
        else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
    }
    return 0;
}

static int json_get_string(const char *s, const char *key, char *out, size_t outsz) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != ':') return -1;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '"') return -1;
    p++;
    size_t o = 0;
    while (*p && *p != '"' && o + 1 < outsz) {
        if (*p == '\\' && p[1]) p++;
        out[o++] = *p++;
    }
    out[o] = 0;
    return 0;
}

static int json_get_int(const char *s, const char *key, int *out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != ':') return -1;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p) return -1;
    *out = (int)v;
    return 0;
}

/* forward declarations */
static void camera_start(void);
static void camera_stop(void);
static void mic_set_wanted(int want);
static void mic_request_playback(void);
static void speaker_request(void);
static void bt_start(void);
static void bt_scan_start(void);
static void wifi_start(void);

static void do_poweroff(void) {
    broadcastf("{\"type\":\"poweroff_status\",\"ok\":true,\"message\":\"正在关机...\"}");
    led_set(0);
    sync();
    char *a1[] = { "/sbin/poweroff", NULL };
    run_cmd(a1);
    char *a2[] = { "/sbin/poweroff", "-f", NULL };
    run_cmd(a2);
    char *a3[] = { "poweroff", "-f", NULL };
    run_cmd(a3);
    broadcastf("{\"type\":\"poweroff_status\",\"ok\":false,\"message\":\"关机失败\"}");
}

static void handle_command(const char *msg) {
    char type[32] = {0};
    if (json_get_string(msg, "type", type, sizeof(type)) < 0) return;

    if (strcmp(type, "led") == 0) {
        int v = 0;
        if (json_get_int(msg, "brightness", &v) == 0) {
            led_set(v);
            broadcastf("{\"type\":\"led_state\",\"brightness\":%d}", g_led_brightness);
        }
    } else if (strcmp(type, "camera_start") == 0) {
        camera_start();
    } else if (strcmp(type, "camera_stop") == 0) {
        camera_stop();
    } else if (strcmp(type, "mic_start") == 0) {
        mic_set_wanted(1);
    } else if (strcmp(type, "mic_stop") == 0) {
        mic_set_wanted(0);
    } else if (strcmp(type, "mic_playback") == 0) {
        mic_request_playback();
    } else if (strcmp(type, "speaker_test") == 0) {
        speaker_request();
    } else if (strcmp(type, "bt_start") == 0) {
        bt_start();
    } else if (strcmp(type, "bt_scan") == 0) {
        bt_scan_start();
    } else if (strcmp(type, "wifi_start") == 0) {
        wifi_start();
    } else if (strcmp(type, "poweroff") == 0) {
        do_poweroff();
    } else if (strcmp(type, "get_status") == 0) {
        struct stat st;
        int adb_on = (stat(ADP_ON_FILE, &st) == 0);
        broadcastf("{\"type\":\"status\",\"led\":%d,\"adb\":%s}",
                   g_led_brightness, adb_on ? "true" : "false");
    }
}

static void ws_client_loop(int fd) {
    /* send hello */
    {
        struct stat st;
        int adb_on = (stat(ADP_ON_FILE, &st) == 0);
        broadcastf("{\"type\":\"hello\",\"led\":%d,\"adb\":%s}",
                   g_led_brightness, adb_on ? "true" : "false");
    }

    while (!g_stop) {
        uint8_t h[2];
        if (recv_exact(fd, h, 2) < 0) break;
        int opcode = h[0] & 0x0F;
        int masked = (h[1] & 0x80) != 0;
        uint64_t len = h[1] & 0x7F;
        if (len == 126) {
            uint8_t ext[2];
            if (recv_exact(fd, ext, 2) < 0) break;
            len = ((uint64_t)ext[0] << 8) | ext[1];
        } else if (len == 127) {
            uint8_t ext[8];
            if (recv_exact(fd, ext, 8) < 0) break;
            len = 0;
            for (int i = 0; i < 8; i++) len = (len << 8) | ext[i];
        }
        if (len > 65536) break;
        uint8_t mask[4] = {0};
        if (masked && recv_exact(fd, mask, 4) < 0) break;
        uint8_t *payload = (uint8_t *)malloc((size_t)len + 1);
        if (!payload) break;
        if (len > 0 && recv_exact(fd, payload, (size_t)len) < 0) {
            free(payload);
            break;
        }
        for (size_t i = 0; i < len; i++) {
            if (masked) payload[i] ^= mask[i & 3];
        }
        payload[len] = 0;

        if (opcode == 0x8) { /* close */
            free(payload);
            break;
        } else if (opcode == 0x9) { /* ping -> pong */
            uint8_t pong[2 + 65536];
            if (len <= 125) {
                pong[0] = 0x8A;
                pong[1] = (uint8_t)len;
                memcpy(pong + 2, payload, (size_t)len);
                pthread_mutex_lock(&g_ws_mu);
                send_all_fd(fd, pong, 2 + (size_t)len);
                pthread_mutex_unlock(&g_ws_mu);
            }
            free(payload);
        } else if (opcode == 0x1) { /* text */
            handle_command((char *)payload);
            free(payload);
        } else {
            free(payload);
        }
    }
}

static void *ws_client_thread(void *arg) {
    int fd = (int)(intptr_t)arg;
    ws_client_loop(fd);
    pthread_mutex_lock(&g_ws_mu);
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (g_ws_clients[i] == fd) g_ws_clients[i] = -1;
    }
    pthread_mutex_unlock(&g_ws_mu);
    close(fd);
    return NULL;
}

static void ws_server_loop(void) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) return;
    int one = 1;
    fcntl(lfd, F_SETFD, FD_CLOEXEC);
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(WS_PORT);
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(lfd);
        return;
    }
    listen(lfd, 4);

    while (!g_stop) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(lfd, &rfds);
        struct timeval tv = { 0, 200000 };
        int rc = select(lfd + 1, &rfds, NULL, NULL, &tv);
        if (rc <= 0) continue;
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) continue;
        struct timeval rcv = { 0, 200000 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &rcv, sizeof(rcv));
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

        /* HTTP upgrade handshake */
        char req[4096];
        size_t used = 0;
        int header_done = 0;
        while (!header_done && used + 1 < sizeof(req) && !g_stop) {
            ssize_t r = recv(cfd, req + used, sizeof(req) - 1 - used, 0);
            if (r > 0) {
                used += (size_t)r;
                req[used] = 0;
                if (strstr(req, "\r\n\r\n")) header_done = 1;
            } else if (r == 0) {
                break;
            } else if (!(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                break;
            }
        }
        if (!header_done) { close(cfd); continue; }

        char *keyp = strstr(req, "Sec-WebSocket-Key:");
        if (!keyp) keyp = strstr(req, "sec-websocket-key:");
        if (!keyp) { close(cfd); continue; }
        keyp += strlen("Sec-WebSocket-Key:");
        while (*keyp == ' ' || *keyp == '\t') keyp++;
        char key[128];
        size_t kl = 0;
        while (*keyp && *keyp != '\r' && *keyp != '\n' && kl + 1 < sizeof(key)) {
            key[kl++] = *keyp++;
        }
        key[kl] = 0;

        char combined[256];
        snprintf(combined, sizeof(combined),
                 "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
        uint8_t digest[20];
        sha1_ctx sc;
        sha1_init(&sc);
        sha1_update(&sc, combined, strlen(combined));
        sha1_final(&sc, digest);
        char accept[64];
        base64_encode(digest, 20, accept);

        char resp[512];
        snprintf(resp, sizeof(resp),
                 "HTTP/1.1 101 Switching Protocols\r\n"
                 "Upgrade: websocket\r\n"
                 "Connection: Upgrade\r\n"
                 "Sec-WebSocket-Accept: %s\r\n\r\n", accept);
        if (send_all_fd(cfd, resp, strlen(resp)) < 0) { close(cfd); continue; }

        int added = 0;
        pthread_mutex_lock(&g_ws_mu);
        for (int i = 0; i < WS_MAX_CLIENTS; i++) {
            if (g_ws_clients[i] < 0) {
                g_ws_clients[i] = cfd;
                added = 1;
                break;
            }
        }
        pthread_mutex_unlock(&g_ws_mu);
        if (!added) { close(cfd); continue; }

        pthread_t cth;
        if (pthread_create(&cth, NULL, ws_client_thread, (void *)(intptr_t)cfd) == 0) {
            pthread_detach(cth);
        } else {
            pthread_mutex_lock(&g_ws_mu);
            for (int i = 0; i < WS_MAX_CLIENTS; i++) {
                if (g_ws_clients[i] == cfd) g_ws_clients[i] = -1;
            }
            pthread_mutex_unlock(&g_ws_mu);
            close(cfd);
        }
    }
    close(lfd);
}

/* ------------------------------------------------------------------ */
/* Input keys (evdev)                                                  */
/* ------------------------------------------------------------------ */

struct input_event_raw {
    uint64_t tv_sec;
    uint64_t tv_usec;
    uint16_t type;
    uint16_t code;
    int32_t value;
};

struct key_dev {
    const char *path;
    const char *label;
};

static const struct key_dev KEY_DEVS[] = {
    { "/dev/input/event0", "power" },
    { "/dev/input/event2", "vol" },
    { "/dev/input/event3", "switch" },
};

static const char *key_name(uint16_t code) {
    switch (code) {
        case 115: return "vol_up";
        case 114: return "vol_down";
        case 116: return "power";
        case 212: return "switch";
        default: return NULL;
    }
}

static void *key_thread(void *arg) {
    const struct key_dev *kd = (const struct key_dev *)arg;
    while (!g_stop) {
        int fd = open(kd->path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) {
            sleep_ms(1000);
            continue;
        }
        fprintf(stderr, "[helper] opened %s (%s)\n", kd->path, kd->label);
        while (!g_stop) {
            struct pollfd pfd = { fd, POLLIN, 0 };
            int rc = poll(&pfd, 1, 300);
            if (rc <= 0) continue;
            if (!(pfd.revents & POLLIN)) {
                if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
                continue;
            }
            struct input_event_raw ev;
            ssize_t r = read(fd, &ev, sizeof(ev));
            if (r == (ssize_t)sizeof(ev)) {
                if (ev.type == 1) { /* EV_KEY */
                    if (ev.value == 2) continue; /* autorepeat */
                    const char *name = key_name(ev.code);
                    if (name) {
                        int pressed = ev.value ? 1 : 0;
                        broadcastf("{\"type\":\"key\",\"code\":%u,\"name\":\"%s\",\"pressed\":%d}",
                                   (unsigned)ev.code, name, pressed);
                    }
                }
            } else if (r < 0 && errno != EAGAIN && errno != EINTR) {
                break;
            } else if (r == 0) {
                break;
            }
        }
        close(fd);
        sleep_ms(500);
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Camera V4L2 capture                                                 */
/* ------------------------------------------------------------------ */

struct cam_buf {
    void *start;
    size_t length;
};

struct cam_ctx {
    int fd;
    int is_mplane;
    uint32_t buf_type;
    int width, height, stride;
    uint32_t pixfmt;
    struct cam_buf bufs[4];
    int nbuf;
    int streaming;
};

static volatile int g_cam_stop = 0;
static volatile int g_cam_busy = 0;
static pthread_mutex_t g_cam_ctrl_mu = PTHREAD_MUTEX_INITIALIZER;

static int ioctl_retry(int fd, unsigned long req, void *arg) {
    while (1) {
        int rc = ioctl(fd, req, arg);
        if (rc >= 0) return 0;
        if (errno != EINTR) return -1;
    }
}

static void cam_close(struct cam_ctx *c) {
    if (c->fd < 0) return;
    if (c->streaming) {
        uint32_t ty = c->buf_type;
        ioctl_retry(c->fd, VIDIOC_STREAMOFF, &ty);
        c->streaming = 0;
    }
    for (int i = 0; i < c->nbuf; i++) {
        if (c->bufs[i].start && c->bufs[i].start != MAP_FAILED)
            munmap(c->bufs[i].start, c->bufs[i].length);
    }
    close(c->fd);
    c->fd = -1;
    c->nbuf = 0;
}

static int cam_open_single(const char *dev, struct cam_ctx *c) {
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    int fd = open(dev, O_RDWR | O_NONBLOCK);
    if (fd < 0) return -1;

    struct v4l2_capability cap;
    memset(&cap, 0, sizeof(cap));
    if (ioctl_retry(fd, VIDIOC_QUERYCAP, &cap) < 0) { close(fd); return -1; }
    uint32_t caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
    int is_mplane = (caps & V4L2_CAP_VIDEO_CAPTURE_MPLANE) != 0;
    int is_splane = (caps & V4L2_CAP_VIDEO_CAPTURE) != 0;
    if ((!is_mplane && !is_splane) || !(caps & V4L2_CAP_STREAMING)) {
        close(fd);
        return -1;
    }
    uint32_t buf_type = is_mplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE
                                  : V4L2_BUF_TYPE_VIDEO_CAPTURE;

    uint32_t pref_fmts[] = { V4L2_PIX_FMT_NV12, V4L2_PIX_FMT_GREY, V4L2_PIX_FMT_YUYV };
    struct v4l2_format fmt;
    int got = 0;
    int width = 0, height = 0, stride = 0;
    uint32_t pixfmt = 0;
    for (size_t i = 0; i < sizeof(pref_fmts) / sizeof(pref_fmts[0]) && !got; i++) {
        memset(&fmt, 0, sizeof(fmt));
        fmt.type = buf_type;
        if (is_mplane) {
            fmt.fmt.pix_mp.width = OUT_W;
            fmt.fmt.pix_mp.height = OUT_H;
            fmt.fmt.pix_mp.pixelformat = pref_fmts[i];
            fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
            fmt.fmt.pix_mp.num_planes = 1;
        } else {
            fmt.fmt.pix.width = OUT_W;
            fmt.fmt.pix.height = OUT_H;
            fmt.fmt.pix.pixelformat = pref_fmts[i];
            fmt.fmt.pix.field = V4L2_FIELD_NONE;
        }
        if (ioctl_retry(fd, VIDIOC_S_FMT, &fmt) == 0) {
            if (is_mplane) {
                width = (int)fmt.fmt.pix_mp.width;
                height = (int)fmt.fmt.pix_mp.height;
                stride = (int)fmt.fmt.pix_mp.plane_fmt[0].bytesperline;
                pixfmt = fmt.fmt.pix_mp.pixelformat;
            } else {
                width = (int)fmt.fmt.pix.width;
                height = (int)fmt.fmt.pix.height;
                stride = (int)fmt.fmt.pix.bytesperline;
                pixfmt = fmt.fmt.pix.pixelformat;
            }
            if (stride < width) stride = width;
            if ((pixfmt == V4L2_PIX_FMT_NV12 || pixfmt == V4L2_PIX_FMT_NV21 ||
                 pixfmt == V4L2_PIX_FMT_GREY || pixfmt == V4L2_PIX_FMT_YUYV) &&
                width >= 48 && height >= 48) {
                got = 1;
            }
        }
    }
    if (!got) { close(fd); return -1; }

    struct v4l2_streamparm parm;
    memset(&parm, 0, sizeof(parm));
    parm.type = buf_type;
    parm.parm.capture.timeperframe.numerator = 1;
    parm.parm.capture.timeperframe.denominator = 30;
    ioctl_retry(fd, VIDIOC_S_PARM, &parm);

    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 4;
    req.type = buf_type;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl_retry(fd, VIDIOC_REQBUFS, &req) < 0 || req.count < 2) {
        close(fd);
        return -1;
    }

    c->fd = fd;
    c->is_mplane = is_mplane;
    c->buf_type = buf_type;
    c->width = width;
    c->height = height;
    c->stride = stride;
    c->pixfmt = pixfmt;

    for (uint32_t i = 0; i < req.count && i < 4; i++) {
        struct v4l2_plane plane;
        struct v4l2_buffer buf;
        memset(&plane, 0, sizeof(plane));
        memset(&buf, 0, sizeof(buf));
        buf.index = i;
        buf.type = buf_type;
        buf.memory = V4L2_MEMORY_MMAP;
        if (is_mplane) {
            buf.m.planes = &plane;
            buf.length = 1;
        }
        if (ioctl_retry(fd, VIDIOC_QUERYBUF, &buf) < 0) { cam_close(c); return -1; }
        size_t len;
        off_t off;
        if (is_mplane) {
            len = plane.length;
            off = (off_t)plane.m.mem_offset;
        } else {
            len = buf.length;
            off = (off_t)buf.m.offset;
        }
        void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, off);
        if (p == MAP_FAILED) { cam_close(c); return -1; }
        c->bufs[c->nbuf].start = p;
        c->bufs[c->nbuf].length = len;
        c->nbuf++;
    }

    /* queue all */
    for (int i = 0; i < c->nbuf; i++) {
        struct v4l2_plane plane;
        struct v4l2_buffer buf;
        memset(&plane, 0, sizeof(plane));
        memset(&buf, 0, sizeof(buf));
        buf.index = (uint32_t)i;
        buf.type = buf_type;
        buf.memory = V4L2_MEMORY_MMAP;
        if (is_mplane) { buf.m.planes = &plane; buf.length = 1; }
        if (ioctl_retry(fd, VIDIOC_QBUF, &buf) < 0) { cam_close(c); return -1; }
    }
    uint32_t ty = buf_type;
    if (ioctl_retry(fd, VIDIOC_STREAMON, &ty) < 0) { cam_close(c); return -1; }
    c->streaming = 1;
    return 0;
}

static int cam_open(struct cam_ctx *c) {
    if (cam_open_single("/dev/video0", c) == 0) return 0;
    if (cam_open_single("/dev/video1", c) == 0) return 0;
    return -1;
}

static void cam_queue_idx(struct cam_ctx *c, uint32_t idx) {
    struct v4l2_plane plane;
    struct v4l2_buffer buf;
    memset(&plane, 0, sizeof(plane));
    memset(&buf, 0, sizeof(buf));
    buf.index = idx;
    buf.type = c->buf_type;
    buf.memory = V4L2_MEMORY_MMAP;
    if (c->is_mplane) { buf.m.planes = &plane; buf.length = 1; }
    ioctl_retry(c->fd, VIDIOC_QBUF, &buf);
}

/* returns 1 if processed a frame, 0 none, -1 error */
static int cam_poll_latest(struct cam_ctx *c, int *out_idx, int *out_seq) {
    struct pollfd pfd = { c->fd, POLLIN, 0 };
    int rc = poll(&pfd, 1, 60);
    if (rc == 0) return 0;
    if (rc < 0) {
        if (errno == EINTR || errno == EAGAIN) return 0;
        return -1;
    }
    if (!(pfd.revents & POLLIN)) return 0;

    int latest = -1, latest_seq = 0;
    while (1) {
        struct v4l2_plane plane;
        struct v4l2_buffer buf;
        memset(&plane, 0, sizeof(plane));
        memset(&buf, 0, sizeof(buf));
        buf.type = c->buf_type;
        buf.memory = V4L2_MEMORY_MMAP;
        if (c->is_mplane) { buf.m.planes = &plane; buf.length = 1; }
        int r = ioctl(c->fd, VIDIOC_DQBUF, &buf);
        if (r < 0) {
            if (errno == EAGAIN) break;
            if (errno == EINTR) continue;
            return -1;
        }
        if (latest >= 0) cam_queue_idx(c, (uint32_t)latest);
        latest = (int)buf.index;
        latest_seq = (int)buf.sequence;
    }
    if (latest < 0) return 0;
    *out_idx = latest;
    *out_seq = latest_seq;
    return 1;
}

static void write_bmp_from_luma(const char *tmp_path, const char *final_path,
                                const uint8_t *luma, int w, int h, int stride,
                                uint32_t pixfmt, int *mean_out) {
    uint8_t row[(OUT_W * 3 + 3) & ~3];
    int row_bytes = (OUT_W * 3 + 3) & ~3;
    int data_size = row_bytes * OUT_H;
    int file_size = 54 + data_size;
    uint8_t hdr[54];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = (uint8_t)file_size; hdr[3] = (uint8_t)(file_size >> 8);
    hdr[4] = (uint8_t)(file_size >> 16); hdr[5] = (uint8_t)(file_size >> 24);
    hdr[10] = 54;
    hdr[14] = 40;
    hdr[18] = (uint8_t)OUT_W; hdr[19] = (uint8_t)(OUT_W >> 8);
    hdr[22] = (uint8_t)OUT_H; hdr[23] = (uint8_t)(OUT_H >> 8);
    hdr[26] = 1;
    hdr[28] = 24;
    hdr[34] = (uint8_t)data_size; hdr[35] = (uint8_t)(data_size >> 8);
    hdr[36] = (uint8_t)(data_size >> 16); hdr[37] = (uint8_t)(data_size >> 24);

    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) return;
    fwrite(hdr, 1, 54, fp);
    long long sum = 0;
    int is_yuyv = (pixfmt == V4L2_PIX_FMT_YUYV);
    for (int oy = OUT_H - 1; oy >= 0; oy--) {
        int sy = oy * h / OUT_H;
        memset(row, 0, sizeof(row));
        const uint8_t *src_row = luma + (size_t)sy * (size_t)stride;
        for (int ox = 0; ox < OUT_W; ox++) {
            int sx = ox * w / OUT_W;
            uint8_t y = is_yuyv ? src_row[sx * 2] : src_row[sx];
            row[ox * 3 + 0] = y;
            row[ox * 3 + 1] = y;
            row[ox * 3 + 2] = y;
            sum += y;
        }
        fwrite(row, 1, (size_t)row_bytes, fp);
    }
    fclose(fp);
    if (mean_out) *mean_out = (int)(sum / (OUT_W * OUT_H));
    rename(tmp_path, final_path);
}

static void *camera_thread(void *arg) {
    (void)arg;
    struct cam_ctx cam;
    if (cam_open(&cam) < 0) {
        broadcastf("{\"type\":\"camera_status\",\"ok\":false,\"running\":false,\"error\":\"camera open failed\"}");
        g_cam_busy = 0;
        return NULL;
    }
    fprintf(stderr, "[helper] camera opened %dx%d fmt=0x%08x\n",
            cam.width, cam.height, cam.pixfmt);

    long long t0 = now_ms();
    long long last_stat = 0;
    long long last_bmp = 0;
    int frames = 0;
    int seq = 0;
    int mean = 0;
    int toggle = 0;

    while (!g_cam_stop && !g_stop) {
        int idx = -1, fseq = 0;
        int rc = cam_poll_latest(&cam, &idx, &fseq);
        if (rc < 0) {
            broadcastf("{\"type\":\"camera_status\",\"ok\":false,\"running\":false,\"error\":\"v4l2 poll failed\"}");
            break;
        }
        if (rc > 0) {
            frames++;
            seq = fseq;
            long long now = now_ms();
            if (now - last_bmp >= 110) {
                const uint8_t *luma = (const uint8_t *)cam.bufs[idx].start;
                const char *final_path = toggle ? CAM_BMP_B : CAM_BMP_A;
                const char *tmp_path = toggle ? "/tmp/factorytest_cam_b.tmp" : "/tmp/factorytest_cam_a.tmp";
                write_bmp_from_luma(tmp_path, final_path, luma, cam.width, cam.height,
                                    cam.stride, cam.pixfmt, &mean);
                toggle = !toggle;
                last_bmp = now;
            }
            cam_queue_idx(&cam, (uint32_t)idx);
        }
        long long now = now_ms();
        if (now - last_stat >= 400) {
            double secs = (double)(now - t0) / 1000.0;
            if (secs < 0.1) secs = 0.1;
            double fps = (double)frames / secs;
            broadcastf("{\"type\":\"camera_status\",\"ok\":true,\"running\":true,"
                       "\"width\":%d,\"height\":%d,\"cap_w\":%d,\"cap_h\":%d,"
                       "\"fps\":%.1f,\"frames\":%d,\"mean\":%d,\"seq\":%d}",
                       OUT_W, OUT_H, cam.width, cam.height, fps, frames, mean, seq);
            last_stat = now;
        }
    }
    cam_close(&cam);
    broadcastf("{\"type\":\"camera_status\",\"ok\":true,\"running\":false,"
               "\"frames\":%d,\"mean\":%d,\"seq\":%d}", frames, mean, seq);
    fprintf(stderr, "[helper] camera closed after %d frames\n", frames);
    g_cam_busy = 0;
    return NULL;
}

static void camera_start(void) {
    pthread_mutex_lock(&g_cam_ctrl_mu);
    if (g_cam_busy) { pthread_mutex_unlock(&g_cam_ctrl_mu); return; }
    g_cam_busy = 1;
    g_cam_stop = 0;
    pthread_t th;
    if (pthread_create(&th, NULL, camera_thread, NULL) == 0) {
        pthread_detach(th);
    } else {
        g_cam_busy = 0;
    }
    pthread_mutex_unlock(&g_cam_ctrl_mu);
}

static void camera_stop(void) {
    g_cam_stop = 1;
    for (int i = 0; i < 100 && g_cam_busy; i++) sleep_ms(10);
}

/* ------------------------------------------------------------------ */
/* Audio: mic capture + loopback + speaker tone                        */
/* ------------------------------------------------------------------ */

static volatile int g_mic_wanted = 0;
static volatile int g_mic_play_req = 0;
static volatile int g_spk_req = 0;
static pthread_mutex_t g_arec_pid_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile pid_t g_arec_child = -1;

static void wav_write_header(FILE *fp, uint32_t data_len) {
    uint8_t hdr[44];
    uint32_t riff = 36 + data_len;
    memcpy(hdr, "RIFF", 4);
    hdr[4] = (uint8_t)riff; hdr[5] = (uint8_t)(riff >> 8);
    hdr[6] = (uint8_t)(riff >> 16); hdr[7] = (uint8_t)(riff >> 24);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    hdr[16] = 16; hdr[17] = hdr[18] = hdr[19] = 0;
    hdr[20] = 1; hdr[21] = 0; /* PCM */
    hdr[22] = 1; hdr[23] = 0; /* mono */
    uint32_t sr = MIC_RATE;
    hdr[24] = (uint8_t)sr; hdr[25] = (uint8_t)(sr >> 8);
    hdr[26] = (uint8_t)(sr >> 16); hdr[27] = (uint8_t)(sr >> 24);
    uint32_t br = MIC_RATE * 2;
    hdr[28] = (uint8_t)br; hdr[29] = (uint8_t)(br >> 8);
    hdr[30] = (uint8_t)(br >> 16); hdr[31] = (uint8_t)(br >> 24);
    hdr[32] = 2; hdr[33] = 0;
    hdr[34] = 16; hdr[35] = 0;
    memcpy(hdr + 36, "data", 4);
    hdr[40] = (uint8_t)data_len; hdr[41] = (uint8_t)(data_len >> 8);
    hdr[42] = (uint8_t)(data_len >> 16); hdr[43] = (uint8_t)(data_len >> 24);
    fwrite(hdr, 1, 44, fp);
}

static void synth_tone_wav(const char *path) {
    const double freqs[] = { 523.25, 659.25, 783.99, 1046.5 };
    const int durs[] = { 180, 180, 180, 280 };
    FILE *fp = fopen(path, "wb");
    if (!fp) return;
    size_t total_samples = 0;
    for (int i = 0; i < 4; i++) total_samples += (size_t)(MIC_RATE * durs[i] / 1000);
    wav_write_header(fp, (uint32_t)(total_samples * 2));
    int16_t *samples = (int16_t *)malloc(total_samples * sizeof(int16_t));
    if (!samples) { fclose(fp); return; }
    size_t pos = 0;
    for (int n = 0; n < 4; n++) {
        int count = MIC_RATE * durs[n] / 1000;
        int attack = MIC_RATE * 8 / 1000;
        int release = MIC_RATE * 30 / 1000;
        for (int i = 0; i < count; i++) {
            double t = (double)i / (double)MIC_RATE;
            double env = 1.0;
            if (i < attack) env = (double)i / attack;
            else if (i > count - release) env = (double)(count - i) / release;
            double w = 2.0 * 3.141592653589793 * freqs[n] * t;
            double v = (sin(w) + 0.22 * sin(2.0 * w)) * env * 0.42 * 32767.0;
            if (v > 32767.0) v = 32767.0;
            if (v < -32767.0) v = -32767.0;
            samples[pos++] = (int16_t)v;
        }
    }
    fwrite(samples, sizeof(int16_t), total_samples, fp);
    free(samples);
    fclose(fp);
}

static int play_wav_file(const char *path) {
    char *argv[] = { "aplay", "-q", "-D", "default", (char *)path, NULL };
    return run_cmd(argv);
}

static int start_arecord(pid_t *pid_out, int *fd_out) {
    int pfd[2];
    if (pipe(pfd) < 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], 1);
        close(pfd[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, 2); if (dn > 2) close(dn); }
        close_extra_fds();
        execlp("arecord", "arecord", "-q", "-D", "default", "-r", "16000",
               "-c", "1", "-f", "S16_LE", "-t", "raw", NULL);
        _exit(127);
    }
    close(pfd[1]);
    int fl = fcntl(pfd[0], F_GETFL, 0);
    fcntl(pfd[0], F_SETFL, fl | O_NONBLOCK);
    *pid_out = pid;
    *fd_out = pfd[0];
    pthread_mutex_lock(&g_arec_pid_mu);
    g_arec_child = pid;
    pthread_mutex_unlock(&g_arec_pid_mu);
    return 0;
}

static void stop_arecord(pid_t *pid, int *fd) {
    if (*fd >= 0) { close(*fd); *fd = -1; }
    if (*pid > 0) {
        kill(*pid, SIGTERM);
        int st = 0;
        for (int i = 0; i < 50; i++) {
            pid_t r = waitpid(*pid, &st, WNOHANG);
            if (r == *pid || r < 0) break;
            sleep_ms(10);
        }
        kill(*pid, SIGKILL);
        waitpid(*pid, &st, 0);
        *pid = -1;
    }
    pthread_mutex_lock(&g_arec_pid_mu);
    g_arec_child = -1;
    pthread_mutex_unlock(&g_arec_pid_mu);
}

static void *audio_thread(void *arg) {
    (void)arg;
    int16_t *ring = (int16_t *)malloc(sizeof(int16_t) * MIC_RING_SAMPLES);
    if (!ring) return NULL;
    size_t ring_pos = 0;
    size_t ring_filled = 0;
    pid_t arec_pid = -1;
    int arec_fd = -1;
    int mic_running = 0;
    long long last_bcast = 0;
    long long mic_skip_until = 0;

    while (!g_stop) {
        int do_spk = 0, do_play = 0;
        if (g_spk_req) { g_spk_req = 0; do_spk = 1; }
        if (g_mic_play_req) { g_mic_play_req = 0; do_play = 1; }

        if (do_spk || do_play) {
            if (arec_fd >= 0 || arec_pid > 0) {
                stop_arecord(&arec_pid, &arec_fd);
                if (mic_running) {
                    mic_running = 0;
                    broadcastf("{\"type\":\"mic_status\",\"running\":false}");
                }
            }
            mixer_playback_spk();
            if (do_spk) {
                synth_tone_wav(TONE_WAV);
                broadcastf("{\"type\":\"speaker_status\",\"playing\":true,\"ok\":true}");
                int rc = play_wav_file(TONE_WAV);
                broadcastf("{\"type\":\"speaker_status\",\"playing\":false,\"ok\":%s}",
                           rc == 0 ? "true" : "false");
            } else {
                if (ring_filled == 0) {
                    broadcastf("{\"type\":\"playback_done\",\"ok\":false,\"error\":\"no mic data\"}");
                } else {
                    size_t nsamp = ring_filled;
                    int16_t *tmp = (int16_t *)malloc(nsamp * 2);
                    if (tmp) {
                        size_t start = (ring_pos + MIC_RING_SAMPLES - nsamp) % MIC_RING_SAMPLES;
                        for (size_t i = 0; i < nsamp; i++) {
                            tmp[i] = ring[(start + i) % MIC_RING_SAMPLES];
                        }
                        FILE *fp = fopen(MIC_WAV, "wb");
                        if (fp) {
                            wav_write_header(fp, (uint32_t)(nsamp * 2));
                            fwrite(tmp, 2, nsamp, fp);
                            fclose(fp);
                        }
                        free(tmp);
                    }
                    broadcastf("{\"type\":\"speaker_status\",\"playing\":true,\"ok\":true}");
                    int rc = play_wav_file(MIC_WAV);
                    broadcastf("{\"type\":\"speaker_status\",\"playing\":false,\"ok\":%s}",
                               rc == 0 ? "true" : "false");
                    broadcastf("{\"type\":\"playback_done\",\"ok\":%s}",
                               rc == 0 ? "true" : "false");
                }
            }
            continue;
        }

        if (g_mic_wanted && !mic_running) {
            mixer_capture_mic();
            if (start_arecord(&arec_pid, &arec_fd) == 0) {
                mic_running = 1;
                mic_skip_until = now_ms() + 250;
                broadcastf("{\"type\":\"mic_status\",\"running\":true}");
            } else {
                sleep_ms(300);
            }
        } else if (!g_mic_wanted && mic_running) {
            stop_arecord(&arec_pid, &arec_fd);
            mic_running = 0;
            broadcastf("{\"type\":\"mic_status\",\"running\":false}");
        }

        if (mic_running && arec_fd >= 0) {
            struct pollfd pfd = { arec_fd, POLLIN, 0 };
            int rc = poll(&pfd, 1, 80);
            if (rc > 0 && (pfd.revents & POLLIN)) {
                uint8_t buf[4096];
                ssize_t n = read(arec_fd, buf, sizeof(buf));
                if (n > 0) {
                    if (now_ms() < mic_skip_until) {
                        continue;
                    }
                    int ns = (int)(n / 2);
                    double sum_sq = 0.0;
                    int peak = 0;
                    for (int i = 0; i < ns; i++) {
                        int16_t s = (int16_t)((uint16_t)(uint8_t)buf[i * 2] |
                                              ((uint16_t)(uint8_t)buf[i * 2 + 1] << 8));
                        ring[ring_pos] = s;
                        ring_pos = (ring_pos + 1) % MIC_RING_SAMPLES;
                        if (ring_filled < MIC_RING_SAMPLES) ring_filled++;
                        double ds = (double)s;
                        sum_sq += ds * ds;
                        int ap = s < 0 ? -s : s;
                        if (ap > peak) peak = ap;
                    }
                    double rms = ns > 0 ? sqrt(sum_sq / ns) : 0.0;
                    double level = sqrt((rms / 32768.0) * 5.2);
                    if (level > 1.0) level = 1.0;
                    long long now = now_ms();
                    if (now - last_bcast >= 70) {
                        broadcastf("{\"type\":\"mic_level\",\"rms\":%.1f,\"peak\":%d,"
                                   "\"level\":%.3f,\"running\":true}",
                                   rms, peak, level);
                        last_bcast = now;
                    }
                } else if (n == 0) {
                    stop_arecord(&arec_pid, &arec_fd);
                    mic_running = 0;
                    broadcastf("{\"type\":\"mic_status\",\"running\":false}");
                }
            } else if (rc > 0 && (pfd.revents & (POLLERR | POLLHUP))) {
                stop_arecord(&arec_pid, &arec_fd);
                mic_running = 0;
                broadcastf("{\"type\":\"mic_status\",\"running\":false}");
            }
        } else {
            sleep_ms(40);
        }
    }
    stop_arecord(&arec_pid, &arec_fd);
    free(ring);
    return NULL;
}

static void mic_set_wanted(int want) {
    g_mic_wanted = want ? 1 : 0;
}
static void mic_request_playback(void) {
    g_mic_play_req = 1;
}
static void speaker_request(void) {
    g_spk_req = 1;
}

/* ------------------------------------------------------------------ */
/* Bluetooth Classic (BCM4343A1) + WiFi scan + power status            */
/* ------------------------------------------------------------------ */

static volatile int g_bt_busy = 0;
static volatile int g_bt_scan_busy = 0;
static volatile int g_wifi_busy = 0;

static void bt_write_rfkill(int v) {
    char b[8];
    snprintf(b, sizeof(b), "%d\n", v);
    write_file_str("/sys/class/rfkill/rfkill0/state", b);
}

static void bt_mac_from_wlan(char *out, size_t n) {
    char mac[64] = "";
    if (read_file_str("/sys/class/net/wlan0/address", mac, sizeof(mac)) < 0) {
        snprintf(out, n, "20:4E:F6:7D:4E:10");
        return;
    }
    for (char *p = mac; *p; p++) {
        if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
    }
    char *last = strrchr(mac, ':');
    if (!last) { snprintf(out, n, "%s", mac); return; }
    unsigned v = (unsigned)strtoul(last + 1, NULL, 16);
    v ^= 1u;
    *last = 0;
    snprintf(out, n, "%s:%02X", mac, v & 0xFFu);
}

static void *bt_start_thread(void *arg) {
    (void)arg;
    broadcastf("{\"type\":\"bt_status\",\"state\":\"init\",\"message\":\"正在初始化蓝牙...\"}");
    char out[2048];
    char *a_probe[] = { "hciconfig", "hci0", NULL };
    int rc = run_capture(a_probe, out, sizeof(out), 2000);
    if (rc != 0) {
        bt_write_rfkill(0);
        sleep_ms(800);
        bt_write_rfkill(1);
        sleep_ms(800);
        char bt_mac[64];
        bt_mac_from_wlan(bt_mac, sizeof(bt_mac));
        char *bgargs[] = {
            "brcm_patchram_plus1", "--bd_addr", bt_mac, "--enable_hci",
            "--no2bytes", "--use_baudrate_for_download", "--tosleep", "200000",
            "--baudrate", "1500000", "--patchram",
            "/system/etc/firmware/BCM4343A1.hcd", "/dev/ttyS1", NULL
        };
        spawn_background(bgargs, "/tmp/brcm_patchram.log");
        int found = 0;
        for (int i = 0; i < 20 && !g_stop; i++) {
            sleep_ms(400);
            char *a[] = { "hciconfig", "hci0", NULL };
            if (run_capture(a, out, sizeof(out), 1500) == 0) { found = 1; break; }
        }
        if (!found) {
            broadcastf("{\"type\":\"bt_status\",\"state\":\"fail\",\"ok\":false,\"error\":\"hci0 初始化失败\"}");
            g_bt_busy = 0;
            return NULL;
        }
    }

    char *a_reset[] = { "hciconfig", "hci0", "reset", NULL };
    run_capture(a_reset, out, sizeof(out), 3000);
    char *a_up[] = { "hciconfig", "hci0", "up", NULL };
    run_capture(a_up, out, sizeof(out), 2000);
    char *a_name[] = { "hciconfig", "hci0", "name", "TR205-Factory", NULL };
    run_capture(a_name, out, sizeof(out), 2000);
    char *a_class[] = { "hciconfig", "hci0", "class", "0x000100", NULL };
    run_capture(a_class, out, sizeof(out), 2000);
    char *a_scan[] = { "hciconfig", "hci0", "piscan", NULL };
    run_capture(a_scan, out, sizeof(out), 2000);

    char info[2048];
    char *a_info[] = { "hciconfig", "hci0", NULL };
    int irc = run_capture(a_info, info, sizeof(info), 2000);
    char addr[64] = "";
    char *p = strstr(info, "BD Address:");
    if (p) {
        p += 11;
        while (*p == ' ') p++;
        int i = 0;
        while (*p && *p != ' ' && *p != '\n' && *p != '\r' && i < 63) addr[i++] = *p++;
        addr[i] = 0;
    }
    int up = (strstr(info, "UP") != NULL);
    if (irc == 0 && addr[0]) {
        broadcastf("{\"type\":\"bt_status\",\"state\":\"ready\",\"ok\":true,"
                   "\"up\":%s,\"addr\":\"%s\",\"name\":\"TR205-Factory\",\"piscan\":true}",
                   up ? "true" : "false", addr);
    } else {
        broadcastf("{\"type\":\"bt_status\",\"state\":\"fail\",\"ok\":false,\"error\":\"hciconfig 失败\"}");
    }
    g_bt_busy = 0;
    return NULL;
}

static void *bt_scan_thread(void *arg) {
    (void)arg;
    broadcastf("{\"type\":\"bt_scan_result\",\"scanning\":true}");
    char out[4096];
    char *a_rst[] = { "hciconfig", "hci0", "reset", NULL };
    run_capture(a_rst, out, sizeof(out), 2000);
    char *a_up[] = { "hciconfig", "hci0", "up", NULL };
    run_capture(a_up, out, sizeof(out), 2000);
    char *a_ps[] = { "hciconfig", "hci0", "piscan", NULL };
    run_capture(a_ps, out, sizeof(out), 2000);
    char *args[] = { "stdbuf", "-oL", "-eL", "hcitool", "scan", "--length=6", "--flush", NULL };
    int rc = run_capture(args, out, sizeof(out), 12000);
    char macs[8][20];
    char names[8][128];
    int nd = 0;
    char *p = out;
    while (*p && nd < 8) {
        char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        char line[256];
        size_t l = (size_t)(e - p);
        if (l > sizeof(line) - 1) l = sizeof(line) - 1;
        memcpy(line, p, l);
        line[l] = 0;
        if (l > 0 && line[l - 1] == '\r') line[l - 1] = 0;
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (strlen(s) > 17 && s[2] == ':' && s[5] == ':' && s[8] == ':') {
            char *name = s + 17;
            while (*name == '\t' || *name == ' ') name++;
            if (*name) {
                memcpy(macs[nd], s, 17);
                macs[nd][17] = 0;
                snprintf(names[nd], sizeof(names[nd]), "%s", name);
                nd++;
            }
        }
        p = *e ? e + 1 : e;
    }
    char buf[2048];
    size_t pos = 0;
    int ok = (rc == 0 || nd > 0 || strstr(out, "Scanning") != NULL);
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
        "{\"type\":\"bt_scan_result\",\"scanning\":false,\"ok\":%s,\"count\":%d,\"devices\":[",
        ok ? "true" : "false", nd);
    for (int i = 0; i < nd; i++) {
        if (i > 0 && pos + 1 < sizeof(buf)) buf[pos++] = ',';
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "{\"mac\":");
        pos = jappend_quoted(buf, sizeof(buf), pos, macs[i]);
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, ",\"name\":");
        pos = jappend_quoted(buf, sizeof(buf), pos, names[i]);
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "}");
        if (pos >= sizeof(buf) - 2) break;
    }
    if (!ok) {
        snprintf(buf + pos, sizeof(buf) - pos, "],\"error\":\"扫描失败或超时\"}");
    } else {
        snprintf(buf + pos, sizeof(buf) - pos, "]}");
    }
    ws_send_text(buf);
    g_bt_scan_busy = 0;
    return NULL;
}

static void bt_start(void) {
    if (g_bt_busy || g_stop) return;
    g_bt_busy = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, bt_start_thread, NULL) == 0) pthread_detach(th);
    else g_bt_busy = 0;
}

static void bt_scan_start(void) {
    if (g_bt_scan_busy || g_stop) return;
    g_bt_scan_busy = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, bt_scan_thread, NULL) == 0) pthread_detach(th);
    else g_bt_scan_busy = 0;
}

static void *wifi_scan_thread(void *arg) {
    (void)arg;
    broadcastf("{\"type\":\"wifi_status\",\"scanning\":true}");
    char *a_up[] = { "ip", "link", "set", "wlan0", "up", NULL };
    run_cmd(a_up);
    char out[8192];
    char *args[] = { "iw", "dev", "wlan0", "scan", NULL };
    int rc = run_capture(args, out, sizeof(out), 10000);
    char mac[64] = "";
    read_file_str("/sys/class/net/wlan0/address", mac, sizeof(mac));

    char ssids[8][64];
    int sigs[8];
    int nn = 0;
    int in_block = 0, has_ssid = 0, cur_sig = 0;
    char cur_ssid[64] = "";
    char *p = out;
    while (*p) {
        char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        char line[256];
        size_t l = (size_t)(e - p);
        if (l > sizeof(line) - 1) l = sizeof(line) - 1;
        memcpy(line, p, l);
        line[l] = 0;
        if (l > 0 && line[l - 1] == '\r') line[l - 1] = 0;
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;

        if (strncmp(s, "BSS ", 4) == 0) {
            if (in_block && has_ssid && cur_ssid[0]) {
                int found = -1;
                for (int i = 0; i < nn; i++) {
                    if (strcmp(ssids[i], cur_ssid) == 0) { found = i; break; }
                }
                if (found >= 0) {
                    if (cur_sig > sigs[found]) sigs[found] = cur_sig;
                } else if (nn < 8) {
                    snprintf(ssids[nn], sizeof(ssids[nn]), "%s", cur_ssid);
                    sigs[nn] = cur_sig;
                    nn++;
                }
            }
            in_block = 1;
            has_ssid = 0;
            cur_sig = 0;
            cur_ssid[0] = 0;
        } else if (in_block) {
            if (strncmp(s, "signal:", 7) == 0) {
                cur_sig = (int)strtod(s + 7, NULL);
            } else if (strncmp(s, "SSID:", 5) == 0) {
                char *ss = s + 5;
                if (*ss == ' ') ss++;
                snprintf(cur_ssid, sizeof(cur_ssid), "%s", ss);
                has_ssid = 1;
            }
        }
        p = *e ? e + 1 : e;
    }
    if (in_block && has_ssid && cur_ssid[0]) {
        int found = -1;
        for (int i = 0; i < nn; i++) {
            if (strcmp(ssids[i], cur_ssid) == 0) { found = i; break; }
        }
        if (found >= 0) {
            if (cur_sig > sigs[found]) sigs[found] = cur_sig;
        } else if (nn < 8) {
            snprintf(ssids[nn], sizeof(ssids[nn]), "%s", cur_ssid);
            sigs[nn] = cur_sig;
            nn++;
        }
    }

    char buf[2048];
    size_t pos = 0;
    if (rc == -2 || (rc != 0 && nn == 0)) {
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
            "{\"type\":\"wifi_status\",\"scanning\":false,\"ok\":false,"
            "\"error\":\"WiFi 扫描失败或超时\",\"mac\":\"%s\"}", mac);
        ws_send_text(buf);
        g_wifi_busy = 0;
        return NULL;
    }
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
        "{\"type\":\"wifi_status\",\"scanning\":false,\"ok\":true,"
        "\"mac\":\"%s\",\"count\":%d,\"networks\":[", mac, nn);
    for (int i = 0; i < nn; i++) {
        if (i > 0 && pos + 1 < sizeof(buf)) buf[pos++] = ',';
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "{\"ssid\":");
        pos = jappend_quoted(buf, sizeof(buf), pos, ssids[i]);
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
            ",\"signal\":%d}", sigs[i]);
        if (pos >= sizeof(buf) - 2) break;
    }
    snprintf(buf + pos, sizeof(buf) - pos, "]}");
    ws_send_text(buf);
    g_wifi_busy = 0;
    return NULL;
}

static void wifi_start(void) {
    if (g_wifi_busy || g_stop) return;
    g_wifi_busy = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, wifi_scan_thread, NULL) == 0) pthread_detach(th);
    else g_wifi_busy = 0;
}

static void *power_thread(void *arg) {
    (void)arg;
    while (!g_stop) {
        int cap = -1, usb = -1, ac = -1;
        long volt = -999999, curr = -999999;
        char status[32] = "";
        long v;
        v = read_file_long("/sys/class/power_supply/battery/capacity");
        if (v != -999999) cap = (int)v;
        read_file_str("/sys/class/power_supply/battery/status", status, sizeof(status));
        volt = read_file_long("/sys/class/power_supply/battery/voltage_now");
        curr = read_file_long("/sys/class/power_supply/battery/current_now");
        v = read_file_long("/sys/class/power_supply/usb/online");
        if (v != -999999) usb = (int)v;
        v = read_file_long("/sys/class/power_supply/ac/online");
        if (v != -999999) ac = (int)v;
        int ok = (cap >= 0 && cap <= 100 && status[0] != 0);
        broadcastf("{\"type\":\"power_status\",\"ok\":%s,\"capacity\":%d,"
                   "\"status\":\"%s\",\"voltage\":%ld,\"current\":%ld,"
                   "\"usb_online\":%d,\"ac_online\":%d}",
                   ok ? "true" : "false", cap, status, volt, curr, usb, ac);
        for (int i = 0; i < 10 && !g_stop; i++) sleep_ms(50);
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Probe mode (for quick adb debugging)                                */
/* ------------------------------------------------------------------ */

static int run_probe(void) {
    struct cam_ctx cam;
    if (cam_open(&cam) < 0) {
        printf("{\"ok\":false,\"error\":\"camera open failed\"}\n");
        return 1;
    }
    long long t0 = now_ms();
    long long last = 0;
    int frames = 0, mean = 0, seq = 0;
    while (now_ms() - t0 < 1000 && !g_stop) {
        int idx = -1, fseq = 0;
        int rc = cam_poll_latest(&cam, &idx, &fseq);
        if (rc > 0) {
            frames++;
            seq = fseq;
            long long now = now_ms();
            if (now - last >= 110) {
                const uint8_t *luma = (const uint8_t *)cam.bufs[idx].start;
                write_bmp_from_luma("/tmp/factorytest_probe.tmp", CAM_BMP_A,
                                    luma, cam.width, cam.height, cam.stride, cam.pixfmt, &mean);
                last = now;
            }
            cam_queue_idx(&cam, (uint32_t)idx);
        }
    }
    double secs = (double)(now_ms() - t0) / 1000.0;
    printf("{\"ok\":true,\"width\":%d,\"height\":%d,\"cap_w\":%d,\"cap_h\":%d,"
           "\"fmt\":\"%.4s\",\"frames\":%d,\"fps\":%.1f,\"mean\":%d,\"seq\":%d}\n",
           OUT_W, OUT_H, cam.width, cam.height, (const char *)&cam.pixfmt,
           frames, frames / (secs > 0.01 ? secs : 0.01), mean, seq);
    cam_close(&cam);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--probe") == 0) {
        return run_probe();
    }

    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    led_set(0);
    fprintf(stderr, "[helper] factorytestd starting on 127.0.0.1:%d\n", WS_PORT);

    for (size_t i = 0; i < sizeof(KEY_DEVS) / sizeof(KEY_DEVS[0]); i++) {
        pthread_t th;
        if (pthread_create(&th, NULL, key_thread, (void *)&KEY_DEVS[i]) == 0) {
            pthread_detach(th);
        }
    }

    pthread_t audio_th;
    int audio_ok = (pthread_create(&audio_th, NULL, audio_thread, NULL) == 0);
    if (audio_ok) pthread_detach(audio_th);

    pthread_t power_th;
    if (pthread_create(&power_th, NULL, power_thread, NULL) == 0) {
        pthread_detach(power_th);
    }

    ws_server_loop();

    g_cam_stop = 1;
    for (int i = 0; i < 100 && g_cam_busy; i++) sleep_ms(10);
    g_mic_wanted = 0;
    g_stop = 1;
    led_set(0);
    return 0;
}