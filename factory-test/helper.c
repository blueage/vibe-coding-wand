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
#include <ifaddrs.h>
#include <arpa/inet.h>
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
#include <net/if.h>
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

#define VOLUME_FILE "/mnt/sdcard/tr205/volume"
#define VOLUME_DEFAULT 50
static pthread_mutex_t g_vol_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_volume = VOLUME_DEFAULT;

static void volume_set_level(int v) {
    if (v < 0) v = 0;
    if (v > 99) v = 99;
    char arg[32];
    snprintf(arg, sizeof(arg), "%d,%d", v, v);
    char *argv[] = { "amixer", "-c", "0", "cset", "name=MasterP Volume", arg, NULL };
    run_cmd(argv);
}

static void mixer_capture_mic(void) {
    char *argv[] = { "amixer", "-c", "0", "cset", "name=Capture MIC Path", "1", NULL };
    run_cmd(argv);
}

static void mixer_playback_spk(void) {
    char *argv1[] = { "amixer", "-c", "0", "cset", "name=Playback Path", "2", NULL };
    run_cmd(argv1);
    pthread_mutex_lock(&g_vol_mu);
    int v = g_volume;
    pthread_mutex_unlock(&g_vol_mu);
    volume_set_level(v);
}

static void broadcastf(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ws_send_text(buf);
}

static void volume_init(void) {
    int v = VOLUME_DEFAULT;
    FILE *f = fopen(VOLUME_FILE, "r");
    if (f) {
        int x = -1;
        if (fscanf(f, "%d", &x) == 1 && x >= 0 && x <= 99) v = x;
        fclose(f);
    }
    pthread_mutex_lock(&g_vol_mu);
    g_volume = v;
    pthread_mutex_unlock(&g_vol_mu);
    mixer_playback_spk();
}

static void volume_adjust(int delta) {
    pthread_mutex_lock(&g_vol_mu);
    int v = g_volume + delta;
    if (v < 0) v = 0;
    if (v > 99) v = 99;
    g_volume = v;
    volume_set_level(v);
    pthread_mutex_unlock(&g_vol_mu);
    FILE *f = fopen(VOLUME_FILE, "w");
    if (f) {
        fprintf(f, "%d\n", v);
        fclose(f);
    }
    broadcastf("{\"type\":\"volume\",\"volume\":%d}", v);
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
static int screen_is_locked(void);
static void screen_unlock(void);
static void power_lock_set_enabled(int enabled);
static long long screen_auto_sleep_remaining_ms(void);
static void wifi_get_state(int *connected, char *ip, size_t ipn);
static void trigger_battery_upload(void);
static void hermes_record_start(void);
static void hermes_record_stop(void);
static void hermes_record_cancel(void);
static int hermes_net_ready(void);
static void hermes_net_wake(void);
static void hermes_net_resume(void);
static void hermes_net_mark_down(void);
static void mic_set_wanted(int want);
static void mic_request_playback(void);
static void speaker_request(void);
static void bt_start(void);
static void bt_scan_start(void);
static void wifi_start(void);
static void wifi_connect_start(const char *ssid, const char *password, int secure, int saved);
static void wifi_disconnect_start(void);
static void wifi_forget_start(const char *ssid);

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

static pthread_mutex_t g_adb_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_adb_busy = 0;

static int adb_on_file_present(void) {
    struct stat st;
    return stat(ADP_ON_FILE, &st) == 0;
}

static int adb_adbd_running(void) {
    char out[64] = {0};
    char *pa[] = { "pidof", "adbd", NULL };
    run_capture(pa, out, sizeof(out), 1500);
    return out[0] != 0;
}

static void adb_sync_marker(int running) {
    if (running) {
        FILE *f = fopen(ADP_ON_FILE, "w");
        if (f) fclose(f);
    } else {
        unlink(ADP_ON_FILE);
    }
}

static void *adb_toggle_thread(void *arg) {
    int enable = (int)(intptr_t)arg;
    char *argv_on[] = { "/etc/init.d/S50usbdevice", "start", "adb_on", NULL };
    char *argv_off[] = { "/etc/init.d/S50usbdevice", "start", "adb_off", NULL };
    run_cmd(enable ? argv_on : argv_off);
    sleep_ms(150);
    int running = adb_adbd_running();
    int ok = enable ? (running != 0) : (running == 0);
    adb_sync_marker(running);
    broadcastf("{\"type\":\"adb_state\",\"on\":%s,\"ok\":%s,\"message\":\"%s\"}",
               running ? "true" : "false", ok ? "true" : "false",
               ok ? (running ? "ADB 已开启" : "ADB 已关闭")
                  : (enable ? "ADB 开启失败" : "ADB 关闭失败"));
    pthread_mutex_lock(&g_adb_mu);
    g_adb_busy = 0;
    pthread_mutex_unlock(&g_adb_mu);
    return NULL;
}

static void adb_set_start(int enable) {
    pthread_mutex_lock(&g_adb_mu);
    if (g_adb_busy) {
        pthread_mutex_unlock(&g_adb_mu);
        return;
    }
    g_adb_busy = 1;
    pthread_mutex_unlock(&g_adb_mu);
    pthread_t th;
    if (pthread_create(&th, NULL, adb_toggle_thread, (void *)(intptr_t)enable) == 0) {
        pthread_detach(th);
    } else {
        pthread_mutex_lock(&g_adb_mu);
        g_adb_busy = 0;
        pthread_mutex_unlock(&g_adb_mu);
        broadcastf("{\"type\":\"adb_state\",\"on\":%s,\"ok\":false,\"message\":\"ADB 切换失败\"}",
                   adb_on_file_present() ? "true" : "false");
    }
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
    } else if (strcmp(type, "speaker_route") == 0) {
        mixer_playback_spk();
    } else if (strcmp(type, "bt_start") == 0) {
        bt_start();
    } else if (strcmp(type, "bt_scan") == 0) {
        bt_scan_start();
    } else if (strcmp(type, "wifi_start") == 0) {
        wifi_start();
    } else if (strcmp(type, "wifi_connect") == 0) {
        char wssid[128] = "", wpass[128] = "";
        int wsecure = 1, wsaved = 0;
        json_get_int(msg, "secure", &wsecure);
        json_get_int(msg, "saved", &wsaved);
        if (json_get_string(msg, "ssid", wssid, sizeof(wssid)) == 0 && wssid[0]) {
            json_get_string(msg, "password", wpass, sizeof(wpass));
            wifi_connect_start(wssid, wpass, wsecure, wsaved);
        }
    } else if (strcmp(type, "wifi_disconnect") == 0) {
        wifi_disconnect_start();
    } else if (strcmp(type, "wifi_forget") == 0) {
        char fssid[128] = "";
        if (json_get_string(msg, "ssid", fssid, sizeof(fssid)) == 0 && fssid[0])
            wifi_forget_start(fssid);
    } else if (strcmp(type, "adb_set") == 0) {
        int v = 0;
        if (json_get_int(msg, "enabled", &v) == 0) adb_set_start(v ? 1 : 0);
    } else if (strcmp(type, "poweroff") == 0) {
        do_poweroff();
    } else if (strcmp(type, "hermes_record_start") == 0) {
        hermes_record_start();
    } else if (strcmp(type, "hermes_record_stop") == 0) {
        hermes_record_stop();
    } else if (strcmp(type, "hermes_record_cancel") == 0) {
        hermes_record_cancel();
    } else if (strcmp(type, "hermes_net_check") == 0) {
        hermes_net_wake();
    } else if (strcmp(type, "unlock") == 0) {
        screen_unlock();
    } else if (strcmp(type, "lock_enable") == 0) {
        int v = 1;
        if (json_get_int(msg, "enabled", &v) == 0) {
            power_lock_set_enabled(v);
        }
    } else if (strcmp(type, "get_status") == 0) {
        struct stat st;
        int adb_on = (stat(ADP_ON_FILE, &st) == 0);
        int wconn = 0; char wip[32] = "";
        wifi_get_state(&wconn, wip, sizeof(wip));
        pthread_mutex_lock(&g_vol_mu); int vol = g_volume; pthread_mutex_unlock(&g_vol_mu);
        broadcastf("{\"type\":\"status\",\"led\":%d,\"adb\":%s,\"locked\":%d,"
                   "\"auto_sleep_ms\":%lld,\"wifi\":%d,\"wifi_ip\":\"%s\",\"volume\":%d,\"hermes_net\":%d}",
                   g_led_brightness, adb_on ? "true" : "false",
                   screen_is_locked() ? 1 : 0,
                   screen_auto_sleep_remaining_ms(), wconn, wip, vol,
                   hermes_net_ready());
    }
}

static void ws_client_loop(int fd) {
    /* send hello */
    {
        struct stat st;
        int adb_on = (stat(ADP_ON_FILE, &st) == 0);
        int wconn = 0; char wip[32] = "";
        wifi_get_state(&wconn, wip, sizeof(wip));
        pthread_mutex_lock(&g_vol_mu); int vol = g_volume; pthread_mutex_unlock(&g_vol_mu);
        broadcastf("{\"type\":\"hello\",\"led\":%d,\"adb\":%s,\"locked\":%d,"
                   "\"auto_sleep_ms\":%lld,\"wifi\":%d,\"wifi_ip\":\"%s\",\"volume\":%d,\"hermes_net\":%d}",
                   g_led_brightness, adb_on ? "true" : "false",
                   screen_is_locked() ? 1 : 0,
                   screen_auto_sleep_remaining_ms(), wconn, wip, vol,
                   hermes_net_ready());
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

/* ------------------------------------------------------------------ */
/* Power-key screen lock + suspend-to-RAM                              */
/* ------------------------------------------------------------------ */

#define BL_DIR "/sys/class/backlight/backlight"
#define POWER_STATE_PATH "/sys/power/state"
#define POWER_KEY_LOCK_MS 1500

static pthread_mutex_t g_lock_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_suspend_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_screen_locked = 0;
static int g_power_lock_enabled = 1;
static int g_saved_brightness = 200;
static int g_power_down = 0;
static long long g_power_down_ms = 0;
static int g_wake_ignore = 0;
static int g_wake_saw_press = 0;
static long long g_wake_ignore_until = 0;
#define LOCKED_SLEEP_SECS 10
#define IDLE_LOCK_SECS 60
/* While locked and awake (after resume), resuspend automatically if the user
 * does not unlock within this window. 0 means no timer armed (suspended). */
static long long g_auto_sleep_deadline_ms = 0;
/* While unlocked, lock+suspend after the same inactivity timeout. Any key or
 * touchscreen activity pushes this deadline forward. */
static long long g_auto_lock_deadline_ms = 0;

static int screen_is_locked(void) {
    pthread_mutex_lock(&g_lock_mu);
    int v = g_screen_locked;
    pthread_mutex_unlock(&g_lock_mu);
    return v;
}

static void power_lock_set_enabled(int enabled) {
    pthread_mutex_lock(&g_lock_mu);
    g_power_lock_enabled = enabled ? 1 : 0;
    if (!g_screen_locked) {
        g_auto_lock_deadline_ms = g_power_lock_enabled
            ? now_ms() + (long long)IDLE_LOCK_SECS * 1000LL : 0;
    }
    pthread_mutex_unlock(&g_lock_mu);
}

static void activity_ping(void) {
    long long now = now_ms();
    pthread_mutex_lock(&g_lock_mu);
    if (!g_screen_locked && g_power_lock_enabled) {
        g_auto_lock_deadline_ms = now + (long long)IDLE_LOCK_SECS * 1000LL;
    }
    pthread_mutex_unlock(&g_lock_mu);
}

static int power_lock_enabled(void) {
    pthread_mutex_lock(&g_lock_mu);
    int v = g_power_lock_enabled;
    pthread_mutex_unlock(&g_lock_mu);
    return v;
}

static long long screen_auto_sleep_remaining_ms(void) {
    pthread_mutex_lock(&g_lock_mu);
    long long rem = 0;
    if (g_screen_locked && g_auto_sleep_deadline_ms > 0) {
        rem = g_auto_sleep_deadline_ms - now_ms();
        if (rem < 0) rem = 0;
    }
    pthread_mutex_unlock(&g_lock_mu);
    return rem;
}

static void broadcast_lock_state(void) {
    pthread_mutex_lock(&g_lock_mu);
    int locked = g_screen_locked;
    long long rem = 0;
    if (locked && g_auto_sleep_deadline_ms > 0) {
        rem = g_auto_sleep_deadline_ms - now_ms();
        if (rem < 0) rem = 0;
    }
    pthread_mutex_unlock(&g_lock_mu);
    broadcastf("{\"type\":\"lock_state\",\"locked\":%d,\"auto_sleep_ms\":%lld}",
               locked ? 1 : 0, rem);
}

static void backlight_set(int on) {
    char b[16];
    if (on) {
        write_file_str(BL_DIR "/bl_power", "0\n");
        snprintf(b, sizeof(b), "%d\n", g_saved_brightness);
        write_file_str(BL_DIR "/brightness", b);
    } else {
        write_file_str(BL_DIR "/brightness", "0\n");
        write_file_str(BL_DIR "/bl_power", "1\n");
    }
}

static void backlight_init(void) {
    long v = read_file_long(BL_DIR "/brightness");
    if (v > 0 && v <= 255) g_saved_brightness = (int)v;
    else g_saved_brightness = 200;
    char b[16];
    snprintf(b, sizeof(b), "%d\n", g_saved_brightness);
    write_file_str(BL_DIR "/bl_power", "0\n");
    write_file_str(BL_DIR "/brightness", b);
    fprintf(stderr, "[helper] backlight init brightness=%d\n", g_saved_brightness);
}

static void screen_do_unlock(void) {
    pthread_mutex_lock(&g_lock_mu);
    int was = g_screen_locked;
    g_screen_locked = 0;
    g_auto_sleep_deadline_ms = 0;
    if (g_power_lock_enabled)
        g_auto_lock_deadline_ms = now_ms() + (long long)IDLE_LOCK_SECS * 1000LL;
    else
        g_auto_lock_deadline_ms = 0;
    pthread_mutex_unlock(&g_lock_mu);
    if (was) {
        backlight_set(1);
        broadcast_lock_state();
        fprintf(stderr, "[helper] screen unlocked\n");
        fflush(stderr);
        trigger_battery_upload();
        hermes_net_wake();
    }
}

static void screen_unlock(void) {
    screen_do_unlock();
}

/* Suspend with the lock screen kept up. Caller must have g_screen_locked = 1.
 * On resume arms the 30s auto-sleep countdown. */
static void screen_suspend_locked(const char *reason) {
    pthread_mutex_lock(&g_suspend_mu);
    if (!screen_is_locked()) {
        pthread_mutex_unlock(&g_suspend_mu);
        return;
    }
    pthread_mutex_lock(&g_lock_mu);
    g_auto_sleep_deadline_ms = 0;
    g_auto_lock_deadline_ms = 0;
    pthread_mutex_unlock(&g_lock_mu);

    led_set(0);
    camera_stop();
    mic_set_wanted(0);
    broadcast_lock_state();
    /* Let QML render the lock overlay/countdown before the panel goes dark. */
    sleep_ms(150);
    if (!screen_is_locked()) {
        /* Unlocked during the grace period: cancel suspend. */
        backlight_set(1);
        broadcast_lock_state();
        pthread_mutex_unlock(&g_suspend_mu);
        return;
    }
    backlight_set(0);
    sync();
    sleep_ms(30);

    fprintf(stderr, "[helper] entering suspend (%s)\n", reason);
    fflush(stderr);
    int fd = open(POWER_STATE_PATH, O_WRONLY);
    int ok = 0;
    if (fd >= 0) {
        ssize_t w = write(fd, "mem", 3);
        if (w == 3) ok = 1;
        else fprintf(stderr, "[helper] suspend write failed: w=%zd errno=%d\n", w, errno);
        close(fd);
    } else {
        fprintf(stderr, "[helper] open %s failed: errno=%d\n", POWER_STATE_PATH, errno);
    }

    /* Resumed (or suspend failed): stay locked, arm auto-sleep timer. */
    g_wake_ignore = 1;
    g_wake_saw_press = 0;
    g_wake_ignore_until = now_ms() + 800;
    g_power_down = 0;
    pthread_mutex_lock(&g_lock_mu);
    if (g_screen_locked)
        g_auto_sleep_deadline_ms = now_ms() + (long long)LOCKED_SLEEP_SECS * 1000LL;
    pthread_mutex_unlock(&g_lock_mu);
    fprintf(stderr, "[helper] resumed from suspend (%s, ok=%d), auto-sleep=%ds\n",
            reason, ok, LOCKED_SLEEP_SECS);
    fflush(stderr);
    {
        char *wa[] = { "/bin/sh", "/opt/factorytest/wifi_connect.sh", NULL };
        spawn_background(wa, "/tmp/factorytest_wifi_launch.log");
    }
    hermes_net_resume();
    mixer_playback_spk();
    broadcast_lock_state();
    if (!ok) sleep_ms(20);
    else sleep_ms(150);
    backlight_set(1);
    broadcast_lock_state();
    pthread_mutex_unlock(&g_suspend_mu);
}

/* Called on short power-key release while awake and unlocked. Blocks through
 * suspend and returns after resume; the lock screen stays up for the next
 * unlock press/touch. */
static void screen_lock_and_sleep(void) {
    pthread_mutex_lock(&g_lock_mu);
    if (g_screen_locked) {
        pthread_mutex_unlock(&g_lock_mu);
        return;
    }
    g_screen_locked = 1;
    g_auto_sleep_deadline_ms = 0;
    g_auto_lock_deadline_ms = 0;
    pthread_mutex_unlock(&g_lock_mu);
    broadcast_lock_state();
    screen_suspend_locked("power-key");
}

/* Called by the watchdog after 30s without any key/touch activity while
 * unlocked. Locks and suspends just like a short power-key press. */
static void screen_idle_lock_and_sleep(void) {
    pthread_mutex_lock(&g_lock_mu);
    if (g_screen_locked || !g_power_lock_enabled) {
        g_auto_lock_deadline_ms = 0;
        pthread_mutex_unlock(&g_lock_mu);
        return;
    }
    g_screen_locked = 1;
    g_auto_sleep_deadline_ms = 0;
    g_auto_lock_deadline_ms = 0;
    pthread_mutex_unlock(&g_lock_mu);
    fprintf(stderr, "[helper] idle timeout (%ds), auto-locking\n", IDLE_LOCK_SECS);
    fflush(stderr);
    broadcast_lock_state();
    screen_suspend_locked("idle-timeout");
}

/* Watchdog: while awake on the lock screen, re-suspend after 30s without
 * unlocking. QML only displays the countdown; this timer is authoritative. */
static void *lock_watchdog_thread(void *arg) {
    (void)arg;
    while (!g_stop) {
        sleep_ms(200);
        if (g_stop) break;
        long long now = now_ms();
        int due_sleep = 0, due_lock = 0;
        pthread_mutex_lock(&g_lock_mu);
        if (g_screen_locked && g_auto_sleep_deadline_ms > 0 &&
            now >= g_auto_sleep_deadline_ms) {
            g_auto_sleep_deadline_ms = 0;
            due_sleep = 1;
        } else if (!g_screen_locked && g_power_lock_enabled &&
                   g_auto_lock_deadline_ms > 0 &&
                   now >= g_auto_lock_deadline_ms) {
            g_auto_lock_deadline_ms = 0;
            due_lock = 1;
        }
        pthread_mutex_unlock(&g_lock_mu);
        if (due_lock) {
            screen_idle_lock_and_sleep();
        } else if (due_sleep) {
            fprintf(stderr, "[helper] auto-sleep timeout (%ds)\n", LOCKED_SLEEP_SECS);
            fflush(stderr);
            screen_suspend_locked("auto-timeout");
        }
    }
    return NULL;
}

/* Power key state machine. Returns:
 * 0 = normal key event (broadcast to QML)
 * 1 = consumed wake echo (do not broadcast, no action)
 * 2 = broadcast release, then lock+sleep
 * 3 = broadcast release, then unlock */
static int power_key_event(int pressed) {
    long long now = now_ms();
    if (g_wake_ignore) {
        if (now > g_wake_ignore_until) {
            g_wake_ignore = 0;
            g_wake_saw_press = 0;
        } else {
            if (pressed) {
                g_wake_saw_press = 1;
            } else if (g_wake_saw_press) {
                g_wake_ignore = 0;
                g_wake_saw_press = 0;
            } else {
                g_wake_ignore = 0;
            }
            return 1;
        }
    }
    if (pressed) {
        g_power_down = 1;
        g_power_down_ms = now;
        return 0;
    }
    if (!g_power_down) return 0;
    long long dur = now - g_power_down_ms;
    g_power_down = 0;
    if (dur > POWER_KEY_LOCK_MS) return 0;
    if (screen_is_locked()) return 3;
    if (!power_lock_enabled()) return 0;
    return 2;
}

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
    { "/dev/input/event1", "touch" },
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
                if (strcmp(kd->label, "touch") == 0) {
                    /* Any touchscreen contact/finger movement counts as activity */
                    if (ev.type == 3 /* EV_ABS */ ||
                        (ev.type == 1 && ev.value != 0)) {
                        activity_ping();
                    }
                    continue;
                }
                if (ev.type == 1) { /* EV_KEY */
                    if (ev.value == 2) continue; /* autorepeat */
                    const char *name = key_name(ev.code);
                    if (name) {
                        int pressed = ev.value ? 1 : 0;
                        if (pressed) activity_ping();
                        if (strcmp(kd->label, "power") == 0 && ev.code == 116) {
                            int action = power_key_event(pressed);
                            if (action == 1) continue; /* wake echo */
                            broadcastf("{\"type\":\"key\",\"code\":%u,\"name\":\"%s\",\"pressed\":%d}",
                                       (unsigned)ev.code, name, pressed);
                            if (action == 2) screen_lock_and_sleep();
                            else if (action == 3) screen_do_unlock();
                            continue;
                        }
                        if (pressed && ev.code == 115) volume_adjust(10);
                        else if (pressed && ev.code == 114) volume_adjust(-10);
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

/* ------------------------------------------------------------------ */
/* WiFi connection state monitor (shown on lock screen)                */
/* ------------------------------------------------------------------ */

static int g_wifi_conn = 0;
static char g_wifi_ip[32] = "";
static pthread_mutex_t g_wifi_mu = PTHREAD_MUTEX_INITIALIZER;

static int wifi_has_default_route_wlan0(void) {
    FILE *f = fopen("/proc/net/route", "r");
    if (!f) return 0;
    char line[256];
    int found = 0;
    if (fgets(line, sizeof(line), f)) { /* header */ }
    while (fgets(line, sizeof(line), f)) {
        char iface[32], dest[16], gw[16], flags[16];
        if (sscanf(line, "%31s %15s %15s %15s", iface, dest, gw, flags) == 4) {
            if (strcmp(iface, "wlan0") == 0 && strcmp(dest, "00000000") == 0) {
                found = 1;
                break;
            }
        }
    }
    fclose(f);
    return found;
}

static int wifi_read_ip(char *out, size_t n) {
    int ok = 0;
    if (n) out[0] = 0;
    struct ifaddrs *ifas = NULL;
    if (getifaddrs(&ifas) == 0) {
        for (struct ifaddrs *ifa = ifas; ifa; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            if (strcmp(ifa->ifa_name, "wlan0") != 0) continue;
            struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
            unsigned long a = ntohl(sin->sin_addr.s_addr);
            if (a == 0 || ((a >> 16) & 0xFFFF) == 0xA9FE) continue; /* 169.254.x.x */
            snprintf(out, n, "%lu.%lu.%lu.%lu",
                     (a >> 24) & 255, (a >> 16) & 255, (a >> 8) & 255, a & 255);
            ok = 1;
            break;
        }
        freeifaddrs(ifas);
    }
    if (ok && !wifi_has_default_route_wlan0()) ok = 0;
    return ok;
}

static void wifi_get_state(int *connected, char *ip, size_t ipn) {
    pthread_mutex_lock(&g_wifi_mu);
    if (connected) *connected = g_wifi_conn;
    if (ip && ipn) snprintf(ip, ipn, "%s", g_wifi_ip);
    pthread_mutex_unlock(&g_wifi_mu);
}

static void *wifi_monitor_thread(void *arg) {
    (void)arg;
    while (!g_stop) {
        char ip[32];
        int conn = wifi_read_ip(ip, sizeof(ip));
        int changed = 0;
        pthread_mutex_lock(&g_wifi_mu);
        if (conn != g_wifi_conn || strcmp(ip, g_wifi_ip) != 0) changed = 1;
        g_wifi_conn = conn;
        snprintf(g_wifi_ip, sizeof(g_wifi_ip), "%s", ip);
        pthread_mutex_unlock(&g_wifi_mu);
        if (changed) {
            broadcastf("{\"type\":\"wifi_link\",\"connected\":%d,\"ip\":\"%s\"}",
                       conn, ip);
        }
        sleep_ms(1000);
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Battery log upload on unlock (HTTP POST over WiFi)                  */
/* ------------------------------------------------------------------ */

#define UPLOAD_URL_FILE "/opt/factorytest/upload_url"
#define UPLOAD_DEFAULT_URL "http://172.17.13.178:18080"
#define BATTERY_CSV_PATH "/mnt/sdcard/tr205/battery_monitor.csv"
#define BATTERY_SUM_PATH "/mnt/sdcard/tr205/battery_summary.txt"

static pthread_mutex_t g_upload_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_upload_busy = 0;

static int http_connect_timeout(const char *host, int port, int timeout_ms) {
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1) return -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    if (rc < 0 && errno == EINPROGRESS) {
        struct pollfd pfd = { fd, POLLOUT, 0 };
        rc = poll(&pfd, 1, timeout_ms);
        if (rc > 0) {
            int err = 0;
            socklen_t len = sizeof(err);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0) rc = -1;
            else rc = 0;
        } else {
            rc = -1;
        }
    } else if (rc < 0) {
        rc = -1;
    }
    if (rc < 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, flags);
    struct timeval tv;
    tv.tv_sec = 4; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

static int http_post_file(const char *base_url, const char *endpoint,
                          const char *filepath) {
    if (strncmp(base_url, "http://", 7) != 0) return -1;
    const char *hp = base_url + 7;
    const char *slash = strchr(hp, '/');
    const char *end = slash ? slash : hp + strlen(hp);
    const char *colon = memchr(hp, ':', (size_t)(end - hp));
    char host[64] = "";
    int port = 80;
    size_t hlen = colon ? (size_t)(colon - hp) : (size_t)(end - hp);
    if (hlen == 0 || hlen >= sizeof(host)) return -1;
    memcpy(host, hp, hlen);
    host[hlen] = 0;
    if (colon) port = atoi(colon + 1);
    char basepath[128] = "";
    if (slash) {
        size_t plen = strlen(slash);
        if (plen >= sizeof(basepath)) plen = sizeof(basepath) - 1;
        memcpy(basepath, slash, plen);
        basepath[plen] = 0;
        size_t bl = strlen(basepath);
        while (bl > 0 && basepath[bl - 1] == '/') basepath[--bl] = 0;
    }

    FILE *f = fopen(filepath, "rb");
    if (!f) return -2;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -2; }
    long sz = ftell(f);
    if (sz < 0 || sz > 8 * 1024 * 1024) { fclose(f); return -2; }
    rewind(f);
    char *body = (char *)malloc((size_t)sz + 1);
    if (!body) { fclose(f); return -2; }
    size_t nread = fread(body, 1, (size_t)sz, f);
    fclose(f);
    if (nread != (size_t)sz) { free(body); return -2; }

    int fd = http_connect_timeout(host, port, 2500);
    if (fd < 0) { free(body); return -1; }
    char path[384];
    snprintf(path, sizeof(path), "%s%s", basepath, endpoint);
    char hdr[768];
    int hlen2 = snprintf(hdr, sizeof(hdr),
        "POST %s HTTP/1.0\r\nHost: %s:%d\r\nContent-Type: text/plain\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
        path, host, port, (size_t)sz);
    int ok = 0;
    size_t sent = 0;
    if (hlen2 > 0) {
        while (sent < (size_t)hlen2) {
            ssize_t w = send(fd, hdr + sent, (size_t)hlen2 - sent, MSG_NOSIGNAL);
            if (w < 0) { if (errno == EINTR) continue; break; }
            if (w == 0) break;
            sent += (size_t)w;
        }
    }
    if (sent == (size_t)hlen2) {
        sent = 0;
        while (sent < nread) {
            ssize_t w = send(fd, body + sent, nread - sent, MSG_NOSIGNAL);
            if (w < 0) { if (errno == EINTR) continue; break; }
            if (w == 0) break;
            sent += (size_t)w;
        }
        if (sent == nread) {
            char resp[512];
            size_t rlen = 0;
            while (rlen + 1 < sizeof(resp)) {
                ssize_t r = recv(fd, resp + rlen, sizeof(resp) - 1 - rlen, 0);
                if (r <= 0) break;
                rlen += (size_t)r;
            }
            resp[rlen] = 0;
            if (strstr(resp, " 200 ") || strstr(resp, " 201 ") || strstr(resp, " 204 "))
                ok = 1;
        }
    }
    close(fd);
    free(body);
    return ok ? 0 : -1;
}

static void *battery_upload_thread(void *arg) {
    (void)arg;
    /* Give battery_monitor.sh time to log its post-resume sample/GAP row. */
    sleep_ms(2500);
    int wconn = 0;
    char ip[32] = "";
    long long t0 = now_ms();
    while (now_ms() - t0 < 10000) {
        wifi_get_state(&wconn, ip, sizeof(ip));
        if (wconn) break;
        sleep_ms(500);
    }
    char url[256] = "";
    if (read_file_str(UPLOAD_URL_FILE, url, sizeof(url)) < 0 || url[0] == 0) {
        snprintf(url, sizeof(url), "%s", UPLOAD_DEFAULT_URL);
    }
    size_t ul = strlen(url);
    while (ul > 0 && (url[ul - 1] == ' ' || url[ul - 1] == '\t' || url[ul - 1] == '\r'))
        url[--ul] = 0;
    fprintf(stderr, "[helper] uploading battery log to %s (wifi=%d ip=%s)\n",
            url, wconn, ip);
    fflush(stderr);
    int ok_csv = http_post_file(url, "/upload/battery_monitor.csv", BATTERY_CSV_PATH);
    int ok_sum = http_post_file(url, "/upload/battery_summary.txt", BATTERY_SUM_PATH);
    for (int i = 0; i < 2 && (ok_csv != 0 || ok_sum != 0); i++) {
        sleep_ms(2000);
        if (ok_csv != 0) ok_csv = http_post_file(url, "/upload/battery_monitor.csv", BATTERY_CSV_PATH);
        if (ok_sum != 0) ok_sum = http_post_file(url, "/upload/battery_summary.txt", BATTERY_SUM_PATH);
    }
    fprintf(stderr, "[helper] battery upload done csv=%s summary=%s\n",
            ok_csv == 0 ? "ok" : "fail", ok_sum == 0 ? "ok" : "fail");
    fflush(stderr);
    FILE *sf = fopen("/mnt/sdcard/tr205/battery_upload_status.txt", "w");
    if (sf) {
        fprintf(sf, "time=%ld url=%s wifi=%d ip=%s csv=%s summary=%s\n",
                (long)time(NULL), url, wconn, ip,
                ok_csv == 0 ? "ok" : "fail", ok_sum == 0 ? "ok" : "fail");
        fclose(sf);
    }
    pthread_mutex_lock(&g_upload_mu);
    g_upload_busy = 0;
    pthread_mutex_unlock(&g_upload_mu);
    return NULL;
}

static void trigger_battery_upload(void) {
    pthread_mutex_lock(&g_upload_mu);
    if (g_upload_busy) {
        pthread_mutex_unlock(&g_upload_mu);
        return;
    }
    g_upload_busy = 1;
    pthread_mutex_unlock(&g_upload_mu);
    pthread_t th;
    if (pthread_create(&th, NULL, battery_upload_thread, NULL) == 0) {
        pthread_detach(th);
    } else {
        pthread_mutex_lock(&g_upload_mu);
        g_upload_busy = 0;
        pthread_mutex_unlock(&g_upload_mu);
    }
}

/* ------------------------------------------------------------------ */
/* Hermes voice assistant: push-to-talk WAV -> NAS/host over Tailscale */
/* ------------------------------------------------------------------ */

#define HERMES_TARGET_FILE "/opt/factorytest/hermes_target"
#define HERMES_TARGET_DEFAULT "100.77.77.100:18081"
#define HERMES_PROXY_HOST "127.0.0.1"
#define HERMES_PROXY_PORT 1055
#define HERMES_WAV_PATH "/tmp/hermes_ask.wav"
#define HERMES_MAX_REC_MS 120000 /* 2 min: long recitations / multi-sentence queries */

static pthread_mutex_t g_hermes_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_hermes_active = 0;
static int g_hermes_stop_req = 0;
static int g_hermes_cancel_req = 0;
static long long g_hermes_release_ms = 0;
static long long g_hermes_start_ms = 0;

static int hermes_send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) { if (errno == EINTR) continue; return -1; }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int hermes_recv_exact(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n < 0) { if (errno == EINTR) continue; return -1; }
        if (n == 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

/* Length-prefixed PCM frame: 4-byte big-endian length followed by payload. */
static int hermes_send_frame(int fd, const void *data, size_t len) {
    uint32_t n = htonl((uint32_t)len);
    if (hermes_send_all(fd, &n, 4) < 0) return -1;
    if (len > 0 && hermes_send_all(fd, data, len) < 0) return -1;
    return 0;
}

/* Connect to target via the pen's Tailscale userspace SOCKS5 proxy. */
static int hermes_socks5_connect(const char *host, int port) {
    int fd = http_connect_timeout(HERMES_PROXY_HOST, HERMES_PROXY_PORT, 2500);
    if (fd < 0) return -1;
    /* Keep the handshake short so a cold Tailscale path can be retried quickly. */
    struct timeval tv;
    tv.tv_sec = 8; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    uint8_t greet[3] = { 0x05, 0x01, 0x00 };
    if (hermes_send_all(fd, greet, 3) < 0) { close(fd); return -1; }
    uint8_t rep[2];
    if (hermes_recv_exact(fd, rep, 2) < 0 || rep[0] != 5 || rep[1] != 0) {
        close(fd); return -1;
    }
    struct sockaddr_in tgt;
    memset(&tgt, 0, sizeof(tgt));
    tgt.sin_family = AF_INET;
    if (inet_pton(AF_INET, host, &tgt.sin_addr) != 1) { close(fd); return -1; }
    uint8_t req[10];
    req[0] = 5; req[1] = 1; req[2] = 0; req[3] = 1;
    memcpy(req + 4, &tgt.sin_addr.s_addr, 4);
    uint16_t pn = htons((uint16_t)port);
    memcpy(req + 8, &pn, 2);
    if (hermes_send_all(fd, req, 10) < 0) { close(fd); return -1; }
    uint8_t hdr[4];
    if (hermes_recv_exact(fd, hdr, 4) < 0 || hdr[0] != 5 || hdr[1] != 0) {
        close(fd); return -1;
    }
    if (hdr[3] == 1) {
        uint8_t skip[6];
        if (hermes_recv_exact(fd, skip, 6) < 0) { close(fd); return -1; }
    } else if (hdr[3] == 3) {
        uint8_t l = 0;
        if (hermes_recv_exact(fd, &l, 1) < 0) { close(fd); return -1; }
        uint8_t skip[260];
        if (hermes_recv_exact(fd, skip, (size_t)l + 2) < 0) { close(fd); return -1; }
    } else if (hdr[3] == 4) {
        uint8_t skip[18];
        if (hermes_recv_exact(fd, skip, 18) < 0) { close(fd); return -1; }
    } else {
        close(fd); return -1;
    }
    struct timeval long_tv;
    long_tv.tv_sec = 120; long_tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &long_tv, sizeof(long_tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &long_tv, sizeof(long_tv));
    return fd;
}

static void hermes_get_target(char *host, size_t hostsz, int *port) {
    char line[128] = "";
    if (read_file_str(HERMES_TARGET_FILE, line, sizeof(line)) < 0 || !line[0]) {
        snprintf(line, sizeof(line), "%s", HERMES_TARGET_DEFAULT);
    }
    char *colon = strchr(line, ':');
    if (colon) {
        *colon = 0;
        snprintf(host, hostsz, "%s", line);
        *port = atoi(colon + 1);
    } else {
        snprintf(host, hostsz, "%s", line);
        *port = 18081;
    }
    if (!host[0] || *port <= 0) {
        snprintf(host, hostsz, "100.77.77.100");
        *port = 18081;
    }
}

/* Open a streaming connection via the Tailscale SOCKS5 proxy. */
static int hermes_open_stream_conn(char *host_out, size_t hostsz, int *port_out) {
    char host[64];
    int port = 18081;
    hermes_get_target(host, sizeof(host), &port);
    long long t0 = now_ms();
    /* The first SOCKS dial after suspend can time out while Tailscale is still
     * bringing the WireGuard path up; that attempt wakes the path, so retry. */
    int fd = -1;
    for (int attempt = 0; attempt < 3 && fd < 0; attempt++) {
        if (attempt > 0) sleep_ms(600);
        fd = hermes_socks5_connect(host, port);
    }
    if (fd >= 0) {
        snprintf(host_out, hostsz, "%s", host);
        *port_out = port;
        fprintf(stderr, "[helper] hermes route=tailscale %s:%d (connect=%lldms)\n",
                host, port, now_ms() - t0);
        fflush(stderr);
    }
    return fd;
}

/* POST WAV to the Hermes bridge via SOCKS5; returns JSON body in *out_body. */
static int hermes_upload_wav(const char *path, char **out_body) {
    *out_body = NULL;
    char host[64];
    int port = 18081;
    hermes_get_target(host, sizeof(host), &port);
    FILE *f = fopen(path, "rb");
    if (!f) return -2;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -2; }
    long sz = ftell(f);
    if (sz <= 44) { fclose(f); return -2; }
    rewind(f);

    int fd = hermes_socks5_connect(host, port);
    if (fd < 0) { fclose(f); return -3; }

    char hdr[512];
    int hn = snprintf(hdr, sizeof(hdr),
        "POST /api/v1/ask_audio HTTP/1.0\r\nHost: %s:%d\r\n"
        "Content-Type: audio/wav\r\nContent-Length: %ld\r\nConnection: close\r\n\r\n",
        host, port, sz);
    if (hn <= 0 || hermes_send_all(fd, hdr, (size_t)hn) < 0) {
        fclose(f); close(fd); return -4;
    }
    uint8_t buf[4096];
    size_t nr;
    while ((nr = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (hermes_send_all(fd, buf, nr) < 0) {
            fclose(f); close(fd); return -4;
        }
    }
    fclose(f);

    size_t cap = 65536, used = 0;
    char *resp = (char *)malloc(cap);
    if (!resp) { close(fd); return -5; }
    for (;;) {
        char tmp[4096];
        ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        if (used + (size_t)n + 1 > cap) {
            if (cap >= 524288) break;
            size_t ncap = cap * 2;
            char *nr2 = (char *)realloc(resp, ncap);
            if (!nr2) break;
            resp = nr2;
            cap = ncap;
        }
        memcpy(resp + used, tmp, (size_t)n);
        used += (size_t)n;
    }
    close(fd);
    if (used == 0) { free(resp); return -5; }
    resp[used] = 0;
    char *hdr_end = strstr(resp, "\r\n\r\n");
    if (!hdr_end) { free(resp); return -5; }
    char *sp = strchr(resp, ' ');
    int code = sp ? atoi(sp + 1) : 0;
    char *body = strdup(hdr_end + 4);
    free(resp);
    if (!body) return -5;
    if (code < 200 || code >= 300) {
        if (body[0] != '{') {
            free(body);
            return -6;
        }
    }
    *out_body = body;
    return 0;
}

static void hermes_forward_event_line(const char *line, int *terminal) {
    if (!line || !line[0]) return;
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' ||
                       line[len - 1] == ' ' || line[len - 1] == '\t')) {
        len--;
    }
    if (len == 0) return;
    if (len > 32000) len = 32000;
    char *tmp = (char *)malloc(len + 1);
    if (!tmp) return;
    memcpy(tmp, line, len);
    tmp[len] = 0;
    if (strstr(tmp, "\"event\":\"done\"") || strstr(tmp, "\"event\":\"error\"")) {
        *terminal = 1;
    }
    if (strstr(tmp, "\"event\":\"partial\"") && g_hermes_start_ms > 0) {
        fprintf(stderr, "[helper] hermes partial %lldms after start\n",
                now_ms() - g_hermes_start_ms);
        fflush(stderr);
    }
    if (g_hermes_release_ms > 0 && strstr(tmp, "\"event\":\"recognized\"")) {
        fprintf(stderr, "[helper] hermes recognized %lldms after release\n",
                now_ms() - g_hermes_release_ms);
        fflush(stderr);
    }
    size_t cap = len * 2 + 256;
    char *msg = (char *)malloc(cap);
    if (!msg) { free(tmp); return; }
    size_t pos = 0;
    pos += (size_t)snprintf(msg + pos, cap - pos,
                            "{\"type\":\"hermes_event\",\"raw\":");
    pos = jappend_quoted(msg, cap, pos, tmp);
    if (pos + 2 < cap) {
        msg[pos++] = '}';
        msg[pos] = 0;
    }
    ws_send_text(msg);
    free(msg);
    free(tmp);
}

/* Read an NDJSON streaming response and forward each line to QML. Caller closes fd. */
static int hermes_read_stream_response(int fd, int *terminal_out) {
    *terminal_out = 0;
    size_t hcap = 8192, hlen = 0;
    char *hbuf = (char *)malloc(hcap);
    size_t lcap = 131072, llen = 0;
    char *line = (char *)malloc(lcap);
    if (!hbuf || !line) {
        free(hbuf); free(line); return -5;
    }
    int header_done = 0;
    int status_code = 0;
    int rc = 0;
    for (;;) {
        uint8_t chunk[4096];
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            rc = -7;
            break;
        }
        if (n == 0) break;
        const uint8_t *p = chunk;
        size_t rem = (size_t)n;
        if (!header_done) {
            while (rem > 0 && !header_done) {
                if (hlen + 1 < hcap) hbuf[hlen++] = (char)*p;
                p++; rem--;
                if (hlen >= 4 && hbuf[hlen-4] == '\r' && hbuf[hlen-3] == '\n' &&
                    hbuf[hlen-2] == '\r' && hbuf[hlen-1] == '\n') {
                    hbuf[hlen] = 0;
                    char *sp = strchr(hbuf, ' ');
                    status_code = sp ? atoi(sp + 1) : 0;
                    header_done = 1;
                } else if (hlen >= hcap - 1) {
                    rc = -8;
                    header_done = 1;
                }
            }
            if (rc != 0) break;
        }
        if (header_done) {
            while (rem > 0) {
                uint8_t c = *p++; rem--;
                if (c == '\n') {
                    if (llen < lcap) {
                        line[llen] = 0;
                        hermes_forward_event_line(line, terminal_out);
                    }
                    llen = 0;
                } else if (c != '\r') {
                    if (llen + 1 < lcap) line[llen++] = (char)c;
                }
            }
        }
    }
    if (rc == 0 && header_done && llen > 0) {
        line[llen] = 0;
        hermes_forward_event_line(line, terminal_out);
    }
    free(hbuf);
    free(line);
    if (!header_done) return -8;
    if (status_code < 200 || status_code >= 300) return -9;
    return rc;
}

/* POST WAV to the streaming Hermes endpoint and forward NDJSON events to QML. */
static int hermes_stream_wav(const char *path, int *terminal_out) {
    *terminal_out = 0;
    long long t0 = now_ms();
    FILE *f = fopen(path, "rb");
    if (!f) return -2;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -2; }
    long sz = ftell(f);
    if (sz <= 44) { fclose(f); return -2; }
    rewind(f);

    char host[64] = "";
    int port = 18081;
    int fd = hermes_open_stream_conn(host, sizeof(host), &port);
    if (fd < 0) { fclose(f); return -3; }
    long long t_conn = now_ms();
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct timeval tv;
    tv.tv_sec = 240; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    char hdr_req[512];
    int hn = snprintf(hdr_req, sizeof(hdr_req),
        "POST /api/v1/ask_audio_stream HTTP/1.0\r\nHost: %s:%d\r\n"
        "Content-Type: audio/wav\r\nContent-Length: %ld\r\nConnection: close\r\n\r\n",
        host, port, sz);
    if (hn <= 0 || hermes_send_all(fd, hdr_req, (size_t)hn) < 0) {
        fprintf(stderr, "[helper] hermes send header failed at %lldms\n", now_ms() - t0);
        fflush(stderr);
        fclose(f); close(fd); return -4;
    }
    long long t_hdr = now_ms();
    uint8_t buf[4096];
    size_t nr;
    while ((nr = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (hermes_send_all(fd, buf, nr) < 0) {
            fprintf(stderr, "[helper] hermes send body failed at %lldms (conn=%lld hdr=%lld)\n",
                    now_ms() - t0, t_conn - t0, t_hdr - t0);
            fflush(stderr);
            fclose(f); close(fd); return -4;
        }
    }
    fclose(f);
    fprintf(stderr, "[helper] hermes sent %ld bytes (conn=%lldms hdr=%lldms body=%lldms)\n",
            sz, t_conn - t0, t_hdr - t0, now_ms() - t_hdr);
    fflush(stderr);

    int rc = hermes_read_stream_response(fd, terminal_out);
    close(fd);
    return rc;
}

static void hermes_send_result_raw(const char *body) {
    size_t blen = strlen(body);
    size_t cap = blen * 2 + 512;
    char *msg = (char *)malloc(cap);
    if (!msg) return;
    size_t pos = 0;
    pos += (size_t)snprintf(msg + pos, cap - pos,
                            "{\"type\":\"hermes_result\",\"raw\":");
    pos = jappend_quoted(msg, cap, pos, body);
    if (pos + 2 < cap) {
        msg[pos++] = '}';
        msg[pos] = 0;
    }
    ws_send_text(msg);
    free(msg);
}

static void hermes_send_errorf(const char *fmt, ...) {
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    char msg[1600];
    size_t cap = sizeof(msg), pos = 0;
    pos += (size_t)snprintf(msg + pos, cap - pos,
                            "{\"type\":\"hermes_error\",\"message\":");
    pos = jappend_quoted(msg, cap, pos, text);
    if (pos + 2 < cap) {
        msg[pos++] = '}';
        msg[pos] = 0;
    }
    ws_send_text(msg);
}

/* Background Tailscale/bridge readiness probe. QML disables talk until the
 * end-to-end SOCKS path is actually working, and a probe runs while the pen is
 * still on the lock screen after wake so the first request is not cold. */
static pthread_mutex_t g_hnet_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_hnet_cv = PTHREAD_COND_INITIALIZER;
static int g_hnet_ready = 0;
static int g_hnet_wake = 1;
static int g_hnet_started = 0;

static int hermes_net_ready(void) {
    pthread_mutex_lock(&g_hnet_mu);
    int r = g_hnet_ready;
    pthread_mutex_unlock(&g_hnet_mu);
    return r;
}

static int hermes_net_probe_once(void) {
    char host[64];
    int port = 18081;
    hermes_get_target(host, sizeof(host), &port);
    int fd = hermes_socks5_connect(host, port);
    if (fd < 0) return 0;
    int ok = 0;
    char req[256];
    int n = snprintf(req, sizeof(req),
        "GET /ping HTTP/1.0\r\nHost: %s:%d\r\nConnection: close\r\n\r\n",
        host, port);
    if (n > 0 && hermes_send_all(fd, req, (size_t)n) == 0) {
        struct timeval tv;
        tv.tv_sec = 4; tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        char buf[64];
        ssize_t r = recv(fd, buf, sizeof(buf) - 1, 0);
        if (r >= 4 && memcmp(buf, "HTTP", 4) == 0) ok = 1;
    }
    close(fd);
    return ok;
}

static void *hermes_net_thread(void *arg) {
    (void)arg;
    for (;;) {
        int do_probe = 0;
        pthread_mutex_lock(&g_hnet_mu);
        while (!g_hnet_wake) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += 20;
            int rc = pthread_cond_timedwait(&g_hnet_cv, &g_hnet_mu, &ts);
            if (rc == ETIMEDOUT) { do_probe = 1; break; }
        }
        if (g_hnet_wake) {
            g_hnet_wake = 0;
            do_probe = 1;
        }
        pthread_mutex_unlock(&g_hnet_mu);
        if (!do_probe) continue;
        int ok = hermes_net_probe_once();
        pthread_mutex_lock(&g_hnet_mu);
        int changed = (g_hnet_ready != ok);
        g_hnet_ready = ok;
        pthread_mutex_unlock(&g_hnet_mu);
        if (changed) {
            broadcastf("{\"type\":\"hermes_net\",\"ready\":%d}", ok);
            fprintf(stderr, "[helper] hermes net ready=%d\n", ok);
            fflush(stderr);
        }
        if (!ok) {
            sleep_ms(800);
            pthread_mutex_lock(&g_hnet_mu);
            g_hnet_wake = 1;
            pthread_mutex_unlock(&g_hnet_mu);
        }
    }
    return NULL;
}

static void hermes_net_wake_common(int reset_ready) {
    int start = 0, changed = 0;
    pthread_mutex_lock(&g_hnet_mu);
    if (reset_ready && g_hnet_ready) {
        g_hnet_ready = 0;
        changed = 1;
    }
    g_hnet_wake = 1;
    if (!g_hnet_started) {
        g_hnet_started = 1;
        start = 1;
    }
    pthread_cond_signal(&g_hnet_cv);
    pthread_mutex_unlock(&g_hnet_mu);
    if (changed) broadcastf("{\"type\":\"hermes_net\",\"ready\":0}");
    if (start) {
        pthread_t th;
        if (pthread_create(&th, NULL, hermes_net_thread, NULL) == 0) {
            pthread_detach(th);
        } else {
            pthread_mutex_lock(&g_hnet_mu);
            g_hnet_started = 0;
            pthread_mutex_unlock(&g_hnet_mu);
        }
    }
}

static void hermes_net_wake(void) { hermes_net_wake_common(0); }
static void hermes_net_resume(void) { hermes_net_wake_common(1); }
static void hermes_net_mark_down(void) { hermes_net_wake_common(1); }

typedef struct HermesJob {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint8_t *pcm;
    size_t cap;
    size_t len;
    int refs;
    int done;
    int cancel;
    int too_short;
    int net_failed;
} HermesJob;

#define HERMES_PCM_END "TR205_PCM_END_V1\n"

/* Lightweight 4-bit IMA ADPCM encoder: cuts live audio upload to 8 KB/s
 * (16 kHz mono) so streaming stays real-time over the pen's slow Tailscale
 * userspace upload path. Decoded back to 16-bit PCM on the host bridge. */
static const int ADPCM_INDEX_TABLE[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};
static const int ADPCM_STEP_TABLE[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
    1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635,
    13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

typedef struct AdpcmEnc {
    int predictor;
    int index;
} AdpcmEnc;

static void adpcm_enc_init(AdpcmEnc *e) {
    e->predictor = 0;
    e->index = 0;
}

static int adpcm_enc_sample(AdpcmEnc *e, int16_t sample) {
    int step = ADPCM_STEP_TABLE[e->index];
    int diff = (int)sample - e->predictor;
    int sign = 0;
    if (diff < 0) { sign = 8; diff = -diff; }
    int code = 0;
    int delta = step >> 3;
    if (diff >= step) { code |= 4; diff -= step; delta += step; }
    if (diff >= (step >> 1)) { code |= 2; diff -= step >> 1; delta += step >> 1; }
    if (diff >= (step >> 2)) { code |= 1; diff -= step >> 2; delta += step >> 2; }
    if (sign) e->predictor -= delta;
    else e->predictor += delta;
    if (e->predictor > 32767) e->predictor = 32767;
    else if (e->predictor < -32768) e->predictor = -32768;
    e->index += ADPCM_INDEX_TABLE[code | sign];
    if (e->index < 0) e->index = 0;
    else if (e->index > 88) e->index = 88;
    return code | sign;
}

typedef struct HermesReader {
    int fd;
    int terminal;
    int rc;
} HermesReader;

static void *hermes_reader_thread(void *arg) {
    HermesReader *rd = (HermesReader *)arg;
    rd->rc = hermes_read_stream_response(rd->fd, &rd->terminal);
    return NULL;
}

static void hermes_job_release(HermesJob *job) {
    pthread_mutex_lock(&job->mu);
    int refs = --job->refs;
    pthread_mutex_unlock(&job->mu);
    if (refs <= 0) {
        pthread_cond_destroy(&job->cv);
        pthread_mutex_destroy(&job->mu);
        free(job->pcm);
        free(job);
    }
}

/* Uploads raw PCM to the bridge while the user is still speaking, then
 * half-closes after an END marker so recognition starts right at release. */
static void *hermes_upload_thread(void *arg) {
    HermesJob *job = (HermesJob *)arg;
    long long t0 = now_ms();
    char host[64] = "";
    int port = 18081;
    int fd = hermes_open_stream_conn(host, sizeof(host), &port);
    if (fd < 0) {
        hermes_net_mark_down();
        pthread_mutex_lock(&job->mu);
        int suppress = job->cancel || job->too_short;
        job->net_failed = 1;
        pthread_cond_broadcast(&job->cv);
        pthread_mutex_unlock(&job->mu);
        if (!suppress) hermes_send_errorf("无法连接 Hermes（Tailscale 代理 1055 未就绪）");
        hermes_job_release(job);
        return NULL;
    }
    long long t_conn = now_ms();
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct timeval tv;
    tv.tv_sec = 240; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    tv.tv_sec = 10; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    fprintf(stderr, "[helper] hermes stream connected %lldms\n", t_conn - t0);
    fflush(stderr);

    char hdr_req[512];
    int hn = snprintf(hdr_req, sizeof(hdr_req),
        "POST /api/v1/ask_audio_pcm_stream HTTP/1.0\r\nHost: %s:%d\r\n"
        "Content-Type: audio/pcm; rate=16000; channels=1; bits=16\r\n"
        "X-TR205-Frame: len32be\r\n"
        "X-TR205-Audio: adpcm4\r\n"
        "Connection: close\r\n\r\n", host, port);
    int failed = 0;
    if (hn <= 0 || hermes_send_all(fd, hdr_req, (size_t)hn) < 0) failed = 1;
    HermesReader rd;
    memset(&rd, 0, sizeof(rd));
    rd.fd = fd;
    rd.rc = -1;
    pthread_t rth;
    int reader_started = 0;
    if (!failed) {
        if (pthread_create(&rth, NULL, hermes_reader_thread, &rd) == 0) {
            reader_started = 1;
        } else {
            failed = 1;
        }
    }
    AdpcmEnc aenc;
    adpcm_enc_init(&aenc);
    int have_lo_byte = 0;
    uint8_t lo_byte = 0;
    int have_nib = 0;
    uint8_t lo_nib = 0;
    uint8_t eout[4096];
    size_t eout_len = 0;
    size_t sent = 0;        /* raw PCM bytes encoded so far */
    size_t enc_bytes = 0;   /* encoded ADPCM bytes sent */
    int abort_client = 0;
    while (!failed) {
        pthread_mutex_lock(&job->mu);
        while (!job->cancel && !job->net_failed && job->len == sent && !job->done) {
            pthread_cond_wait(&job->cv, &job->mu);
        }
        if (job->cancel) {
            abort_client = 1;
            pthread_mutex_unlock(&job->mu);
            break;
        }
        if (job->net_failed) {
            pthread_mutex_unlock(&job->mu);
            failed = 1;
            break;
        }
        size_t target = job->len;
        int done = job->done;
        int too_short = job->too_short;
        pthread_mutex_unlock(&job->mu);
        size_t pos = sent;
        while (pos < target) {
            uint8_t b = job->pcm[pos++];
            if (!have_lo_byte) {
                lo_byte = b;
                have_lo_byte = 1;
                continue;
            }
            int16_t sample = (int16_t)((uint16_t)lo_byte | ((uint16_t)b << 8));
            have_lo_byte = 0;
            int code = adpcm_enc_sample(&aenc, sample);
            if (!have_nib) {
                lo_nib = (uint8_t)code;
                have_nib = 1;
            } else {
                eout[eout_len++] = (uint8_t)(lo_nib | ((uint8_t)code << 4));
                have_nib = 0;
            }
            if (eout_len >= 1024) {
                if (hermes_send_frame(fd, eout, eout_len) < 0) {
                    failed = 1;
                    break;
                }
                enc_bytes += eout_len;
                eout_len = 0;
            }
        }
        sent = pos;
        if (failed) break;
        if (eout_len > 0) {
            if (hermes_send_frame(fd, eout, eout_len) < 0) {
                failed = 1;
                break;
            }
            enc_bytes += eout_len;
            eout_len = 0;
        }
        if (done && sent >= target) {
            if (too_short) abort_client = 1;
            break;
        }
    }
    if (failed) {
        pthread_mutex_lock(&job->mu);
        int suppress = job->cancel || job->too_short;
        job->net_failed = 1;
        pthread_cond_broadcast(&job->cv);
        pthread_mutex_unlock(&job->mu);
        if (reader_started) {
            shutdown(fd, SHUT_RDWR);
            pthread_join(rth, NULL);
        }
        close(fd);
        fprintf(stderr, "[helper] hermes stream send failed after %zu bytes\n", sent);
        fflush(stderr);
        if (!suppress) hermes_send_errorf("向 Hermes 发送音频失败");
        hermes_job_release(job);
        return NULL;
    }
    if (abort_client) {
        /* Explicit abort frame lets the bridge drop the cloud ASR session at once. */
        uint32_t abort_magic = htonl(0xFFFFFFFFu);
        hermes_send_all(fd, &abort_magic, 4);
        if (reader_started) {
            shutdown(fd, SHUT_RDWR);
            pthread_join(rth, NULL);
        }
        close(fd);
        hermes_job_release(job);
        return NULL;
    }
    if (have_lo_byte) {
        int code = adpcm_enc_sample(&aenc, (int16_t)((uint16_t)lo_byte));
        if (!have_nib) {
            lo_nib = (uint8_t)code;
            have_nib = 1;
        } else {
            eout[eout_len++] = (uint8_t)(lo_nib | ((uint8_t)code << 4));
            have_nib = 0;
        }
        have_lo_byte = 0;
    }
    if (have_nib) {
        eout[eout_len++] = lo_nib;
        have_nib = 0;
    }
    if (eout_len > 0) {
        if (hermes_send_frame(fd, eout, eout_len) < 0) {
            if (reader_started) {
                shutdown(fd, SHUT_RDWR);
                pthread_join(rth, NULL);
            }
            close(fd);
            hermes_job_release(job);
            hermes_send_errorf("向 Hermes 发送音频失败");
            return NULL;
        }
        enc_bytes += eout_len;
        eout_len = 0;
    }
    if (hermes_send_frame(fd, NULL, 0) < 0) {
        if (reader_started) {
            shutdown(fd, SHUT_RDWR);
            pthread_join(rth, NULL);
        }
        close(fd);
        hermes_job_release(job);
        hermes_send_errorf("向 Hermes 发送音频失败");
        return NULL;
    }
    long long flush_ms = g_hermes_release_ms > 0 ? now_ms() - g_hermes_release_ms : -1;
    fprintf(stderr, "[helper] hermes pcm sent %zu raw/%zu adpcm bytes + end (release->flush=%lldms)\n",
            sent, enc_bytes, flush_ms);
    fflush(stderr);
    /* The reader thread has been forwarding live events while we uploaded;
     * wait for the terminal event / response close. */
    if (reader_started) {
        pthread_join(rth, NULL);
    }
    close(fd);
    int terminal = rd.terminal;
    int rc = rd.rc;
    if (!terminal) {
        pthread_mutex_lock(&job->mu);
        int suppress = job->cancel || job->too_short;
        pthread_mutex_unlock(&job->mu);
        if (!suppress) {
            if (rc == -7) hermes_send_errorf("Hermes 回复超时或连接中断");
            else hermes_send_errorf("连接 Hermes 失败（错误码 %d）", rc);
        }
    }
    hermes_job_release(job);
    return NULL;
}

static void *hermes_record_thread(void *arg) {
    (void)arg;
    long long t0 = now_ms();
    size_t pcm_cap = 16000u * 2u * (HERMES_MAX_REC_MS / 1000u);
    pid_t pid = -1;
    int fd = -1;
    HermesJob *job = (HermesJob *)calloc(1, sizeof(HermesJob));
    if (!job) {
        hermes_send_errorf("内存不足");
        goto finish_active;
    }
    pthread_mutex_init(&job->mu, NULL);
    pthread_cond_init(&job->cv, NULL);
    job->refs = 1;
    job->cap = pcm_cap;
    job->pcm = (uint8_t *)malloc(pcm_cap);
    if (!job->pcm) {
        hermes_send_errorf("内存不足");
        hermes_job_release(job);
        goto finish_active;
    }
    mixer_capture_mic();
    if (start_arecord(&pid, &fd) != 0) {
        hermes_send_errorf("无法启动麦克风");
        hermes_job_release(job);
        goto finish_active;
    }
    broadcastf("{\"type\":\"hermes_status\",\"state\":\"recording\","
               "\"message\":\"正在录音...\"}");
    pthread_mutex_lock(&job->mu);
    job->refs++;
    pthread_mutex_unlock(&job->mu);
    pthread_t uth;
    if (pthread_create(&uth, NULL, hermes_upload_thread, job) != 0) {
        pthread_mutex_lock(&job->mu);
        job->refs--;
        pthread_mutex_unlock(&job->mu);
        stop_arecord(&pid, &fd);
        hermes_send_errorf("启动发送线程失败");
        hermes_job_release(job);
        goto finish_active;
    }
    pthread_detach(uth);
    while (!g_stop) {
        int stop = 0, netfail = 0;
        pthread_mutex_lock(&g_hermes_mu);
        stop = g_hermes_stop_req;
        pthread_mutex_unlock(&g_hermes_mu);
        pthread_mutex_lock(&job->mu);
        netfail = job->net_failed;
        pthread_mutex_unlock(&job->mu);
        if (stop || netfail || now_ms() - t0 >= HERMES_MAX_REC_MS) break;
        struct pollfd pfd = { fd, POLLIN, 0 };
        int rc = poll(&pfd, 1, 30);
        if (rc > 0 && (pfd.revents & POLLIN)) {
            uint8_t tmp[4096];
            ssize_t n = read(fd, tmp, sizeof(tmp));
            if (n > 0) {
                pthread_mutex_lock(&job->mu);
                size_t cp = (size_t)n;
                if (job->len + cp > job->cap) cp = job->cap - job->len;
                if (cp > 0) {
                    memcpy(job->pcm + job->len, tmp, cp);
                    job->len += cp;
                }
                pthread_cond_broadcast(&job->cv);
                pthread_mutex_unlock(&job->mu);
            } else if (n == 0) {
                break;
            } else if (errno != EAGAIN && errno != EINTR) {
                break;
            }
        } else if (rc > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            break;
        }
    }
    stop_arecord(&pid, &fd);
    int cancelled = 0;
    pthread_mutex_lock(&g_hermes_mu);
    cancelled = g_hermes_cancel_req;
    pthread_mutex_unlock(&g_hermes_mu);
    int netfail = 0, too_short = 0;
    pthread_mutex_lock(&job->mu);
    netfail = job->net_failed;
    if (cancelled) {
        job->cancel = 1;
    } else if (!netfail) {
        if (job->len < 16000u * 2u / 4u) { /* < 250 ms */
            too_short = 1;
            job->too_short = 1;
        }
        job->done = 1;
    }
    pthread_cond_broadcast(&job->cv);
    pthread_mutex_unlock(&job->mu);
    if (cancelled) {
        broadcastf("{\"type\":\"hermes_status\",\"state\":\"idle\","
                   "\"message\":\"\"}");
    } else if (netfail) {
        /* uploader already emitted the connection/send error */
    } else if (too_short) {
        hermes_send_errorf("录音太短，请按住多说一会儿");
    } else {
        broadcastf("{\"type\":\"hermes_status\",\"state\":\"thinking\","
                   "\"message\":\"识别并发送给 Hermes...\"}");
    }
    hermes_job_release(job);
finish_active:
    pthread_mutex_lock(&g_hermes_mu);
    g_hermes_active = 0;
    g_hermes_stop_req = 0;
    g_hermes_cancel_req = 0;
    pthread_mutex_unlock(&g_hermes_mu);
    return NULL;
}

static void hermes_record_start(void) {
    pthread_mutex_lock(&g_hermes_mu);
    if (g_hermes_active) {
        pthread_mutex_unlock(&g_hermes_mu);
        return;
    }
    g_hermes_active = 1;
    g_hermes_stop_req = 0;
    g_hermes_cancel_req = 0;
    g_hermes_release_ms = 0;
    g_hermes_start_ms = now_ms();
    pthread_mutex_unlock(&g_hermes_mu);
    pthread_t th;
    if (pthread_create(&th, NULL, hermes_record_thread, NULL) == 0) {
        pthread_detach(th);
    } else {
        pthread_mutex_lock(&g_hermes_mu);
        g_hermes_active = 0;
        pthread_mutex_unlock(&g_hermes_mu);
        hermes_send_errorf("启动录音线程失败");
    }
}

static void hermes_record_stop(void) {
    pthread_mutex_lock(&g_hermes_mu);
    if (g_hermes_active) {
        g_hermes_stop_req = 1;
        g_hermes_release_ms = now_ms();
    }
    pthread_mutex_unlock(&g_hermes_mu);
}

static void hermes_record_cancel(void) {
    pthread_mutex_lock(&g_hermes_mu);
    if (g_hermes_active) {
        g_hermes_stop_req = 1;
        g_hermes_cancel_req = 1;
        g_hermes_release_ms = 0;
    }
    pthread_mutex_unlock(&g_hermes_mu);
}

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

#define WIFI_MAX_NETS 24

static int wpa_cli_run(char *const args[], char *out, size_t outsz, int timeout_ms) {
    char *argv[16];
    int n = 0;
    argv[n++] = "wpa_cli";
    argv[n++] = "-i";
    argv[n++] = "wlan0";
    for (int i = 0; args[i] && n < 15; i++) argv[n++] = args[i];
    argv[n] = NULL;
    return run_capture(argv, out, outsz, timeout_ms);
}

static void wpa_quote(const char *src, char *dst, size_t cap) {
    if (cap < 3) { if (cap) dst[0] = 0; return; }
    size_t o = 0;
    dst[o++] = '"';
    for (const char *p = src; *p && o + 3 < cap; p++) {
        if (*p == '"' || *p == '\\') dst[o++] = '\\';
        dst[o++] = *p;
    }
    dst[o++] = '"';
    dst[o] = 0;
}

static int wifi_wpa_available(void) {
    return access("/var/run/wpa_supplicant/wlan0", F_OK) == 0;
}

static void wifi_ensure_wpa(void) {
    if (wifi_wpa_available()) return;
    const char *conf = "/userdata/cfg/wpa_supplicant.conf";
    if (access(conf, F_OK) != 0) {
        char *a_mk[] = { "mkdir", "-p", "/userdata/cfg", NULL };
        run_cmd(a_mk);
        write_file_str(conf, "ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\ncountry=CN\n");
    }
    char *a_mk2[] = { "mkdir", "-p", "/var/run/wpa_supplicant", NULL };
    run_cmd(a_mk2);
    char *a_rm[] = { "rm", "-f", "/var/run/wpa_supplicant/wlan0", NULL };
    run_cmd(a_rm);
    char *a_ws[] = { "wpa_supplicant", "-B", "-i", "wlan0", "-c", (char *)conf,
                     "-D", "nl80211,wext", "-f", "/tmp/wpa.log", NULL };
    run_cmd(a_ws);
    for (int i = 0; i < 30 && !wifi_wpa_available(); i++) sleep_ms(100);
}

static void wifi_current_ssid(char *out, size_t n) {
    if (n) out[0] = 0;
    if (!wifi_wpa_available()) return;
    char buf[2048];
    char *args[] = { "status", NULL };
    if (wpa_cli_run(args, buf, sizeof(buf), 1500) != 0) return;
    char *p = buf;
    while (*p) {
        char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        size_t l = (size_t)(e - p);
        while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == ' ')) l--;
        if (l > 5 && strncmp(p, "ssid=", 5) == 0) {
            size_t cp = l - 5;
            if (cp >= n) cp = n ? n - 1 : 0;
            memcpy(out, p + 5, cp);
            if (n) out[cp] = 0;
            return;
        }
        p = *e ? e + 1 : e;
    }
}

static int wifi_saved_ssids(char saved[][64], int max) {
    int ns = 0;
    if (!wifi_wpa_available()) return 0;
    char buf[4096];
    char *args[] = { "list_networks", NULL };
    if (wpa_cli_run(args, buf, sizeof(buf), 1500) != 0) return 0;
    char *p = buf;
    while (*p) {
        char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        char line[256];
        size_t l = (size_t)(e - p);
        if (l > sizeof(line) - 1) l = sizeof(line) - 1;
        memcpy(line, p, l);
        line[l] = 0;
        if (l > 0 && line[l - 1] == '\r') line[l - 1] = 0;
        if (line[0] >= '0' && line[0] <= '9') {
            char *t1 = strchr(line, '\t');
            if (t1) {
                char *t2 = strchr(t1 + 1, '\t');
                size_t sl = t2 ? (size_t)(t2 - (t1 + 1)) : strlen(t1 + 1);
                if (sl > 0 && ns < max) {
                    if (sl > 63) sl = 63;
                    memcpy(saved[ns], t1 + 1, sl);
                    saved[ns][sl] = 0;
                    ns++;
                }
            }
        }
        p = *e ? e + 1 : e;
    }
    return ns;
}

static int wifi_find_network(const char *ssid) {
    if (!wifi_wpa_available()) return -1;
    char buf[4096];
    char *args[] = { "list_networks", NULL };
    if (wpa_cli_run(args, buf, sizeof(buf), 1500) != 0) return -1;
    char *p = buf;
    while (*p) {
        char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        char line[256];
        size_t l = (size_t)(e - p);
        if (l > sizeof(line) - 1) l = sizeof(line) - 1;
        memcpy(line, p, l);
        line[l] = 0;
        if (l > 0 && line[l - 1] == '\r') line[l - 1] = 0;
        if (line[0] >= '0' && line[0] <= '9') {
            char *t1 = strchr(line, '\t');
            if (t1 && strncmp(t1 + 1, ssid, strlen(ssid)) == 0) {
                char *t2 = strchr(t1 + 1, '\t');
                if (!t2 || (size_t)(t2 - (t1 + 1)) == strlen(ssid)) {
                    int id = atoi(line);
                    if (id >= 0) return id;
                }
            }
        }
        p = *e ? e + 1 : e;
    }
    return -1;
}

static void wifi_scan_add(char ssids[][64], int *sigs, int *secs, int *nn,
                          const char *ssid, int sig, int sec) {
    if (!ssid || !ssid[0]) return;
    for (int i = 0; i < *nn; i++) {
        if (strcmp(ssids[i], ssid) == 0) {
            if (sig > sigs[i]) sigs[i] = sig;
            if (sec) secs[i] = 1;
            return;
        }
    }
    if (*nn >= WIFI_MAX_NETS) return;
    snprintf(ssids[*nn], 64, "%s", ssid);
    sigs[*nn] = sig;
    secs[*nn] = sec ? 1 : 0;
    (*nn)++;
}

static void *wifi_scan_thread(void *arg) {
    (void)arg;
    broadcastf("{\"type\":\"wifi_status\",\"scanning\":true}");
    char *a_up[] = { "ip", "link", "set", "wlan0", "up", NULL };
    run_cmd(a_up);
    wifi_ensure_wpa();
    static char out[16384];
    out[0] = 0;
    char *args[] = { "iw", "dev", "wlan0", "scan", NULL };
    int rc = run_capture(args, out, sizeof(out), 10000);
    char mac[64] = "";
    read_file_str("/sys/class/net/wlan0/address", mac, sizeof(mac));

    char ssids[WIFI_MAX_NETS][64];
    int sigs[WIFI_MAX_NETS];
    int secs[WIFI_MAX_NETS];
    int nn = 0;
    int in_block = 0, has_ssid = 0, cur_sig = 0, cur_sec = 0;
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
            if (in_block && has_ssid && cur_ssid[0])
                wifi_scan_add(ssids, sigs, secs, &nn, cur_ssid, cur_sig, cur_sec);
            in_block = 1;
            has_ssid = 0;
            cur_sig = 0;
            cur_sec = 0;
            cur_ssid[0] = 0;
        } else if (in_block) {
            if (strncmp(s, "signal:", 7) == 0) {
                cur_sig = (int)strtod(s + 7, NULL);
            } else if (strncmp(s, "SSID:", 5) == 0) {
                char *ss = s + 5;
                if (*ss == ' ') ss++;
                snprintf(cur_ssid, sizeof(cur_ssid), "%s", ss);
                has_ssid = 1;
            } else if (strstr(s, "capability:") && strstr(s, "Privacy")) {
                cur_sec = 1;
            } else if (strncmp(s, "RSN:", 4) == 0 || strncmp(s, "WPA:", 4) == 0) {
                cur_sec = 1;
            }
        }
        p = *e ? e + 1 : e;
    }
    if (in_block && has_ssid && cur_ssid[0])
        wifi_scan_add(ssids, sigs, secs, &nn, cur_ssid, cur_sig, cur_sec);

    char saved[WIFI_MAX_NETS][64];
    int nsaved = wifi_saved_ssids(saved, WIFI_MAX_NETS);
    char cur_connected[64] = "";
    wifi_current_ssid(cur_connected, sizeof(cur_connected));

    int is_saved[WIFI_MAX_NETS];
    int is_conn[WIFI_MAX_NETS];
    for (int i = 0; i < nn; i++) {
        is_saved[i] = 0;
        is_conn[i] = 0;
        for (int j = 0; j < nsaved; j++) {
            if (strcmp(ssids[i], saved[j]) == 0) { is_saved[i] = 1; break; }
        }
        if (cur_connected[0] && strcmp(ssids[i], cur_connected) == 0) is_conn[i] = 1;
    }
    /* sort by signal descending */
    for (int i = 0; i < nn; i++) {
        for (int j = i + 1; j < nn; j++) {
            if (sigs[j] > sigs[i]) {
                int ts = sigs[i]; sigs[i] = sigs[j]; sigs[j] = ts;
                int tsec = secs[i]; secs[i] = secs[j]; secs[j] = tsec;
                int tsv = is_saved[i]; is_saved[i] = is_saved[j]; is_saved[j] = tsv;
                int tcn = is_conn[i]; is_conn[i] = is_conn[j]; is_conn[j] = tcn;
                char tmp[64]; memcpy(tmp, ssids[i], 64); memcpy(ssids[i], ssids[j], 64); memcpy(ssids[j], tmp, 64);
            }
        }
    }

    static char buf[16384];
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
        "\"mac\":\"%s\",\"connected_ssid\":", mac);
    pos = jappend_quoted(buf, sizeof(buf), pos, cur_connected);
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
        ",\"count\":%d,\"networks\":[", nn);
    for (int i = 0; i < nn; i++) {
        if (pos >= sizeof(buf) - 180) break;
        if (i > 0) buf[pos++] = ',';
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "{\"ssid\":");
        pos = jappend_quoted(buf, sizeof(buf), pos, ssids[i]);
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
            ",\"signal\":%d,\"secure\":%d,\"saved\":%d,\"connected\":%d}",
            sigs[i], secs[i], is_saved[i], is_conn[i]);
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

/* ------------------------------------------------------------------ */
/* WiFi connect: wpa_cli provisioning + DHCP, persisted by save_config */
/* ------------------------------------------------------------------ */

static volatile int g_wifi_connect_busy = 0;

typedef struct WifiConnectReq {
    char ssid[128];
    char pass[128];
    int secure;
    int saved;
} WifiConnectReq;

static void wifi_connect_emit(const char *state, const char *ssid,
                              const char *message, const char *ip) {
    char buf[1024];
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
                            "{\"type\":\"wifi_connect_status\",\"state\":\"%s\",\"ssid\":", state);
    pos = jappend_quoted(buf, sizeof(buf), pos, ssid ? ssid : "");
    if (message && message[0]) {
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, ",\"message\":");
        pos = jappend_quoted(buf, sizeof(buf), pos, message);
    }
    if (ip && ip[0]) {
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, ",\"ip\":");
        pos = jappend_quoted(buf, sizeof(buf), pos, ip);
    }
    snprintf(buf + pos, sizeof(buf) - pos, "}");
    ws_send_text(buf);
}

static int wpa_set(const char *id, const char *key, const char *val) {
    char *args[] = { "set_network", (char *)id, (char *)key, (char *)val, NULL };
    char out[512];
    int rc = wpa_cli_run(args, out, sizeof(out), 1500);
    if (rc != 0 || strstr(out, "FAIL") || strstr(out, "FAILED")) return -1;
    return 0;
}

static void *wifi_connect_thread(void *arg) {
    WifiConnectReq *req = (WifiConnectReq *)arg;
    char err[192] = "";
    char out[1024];
    wifi_connect_emit("connecting", req->ssid, NULL, NULL);
    wifi_ensure_wpa();

    int net_id = wifi_find_network(req->ssid);
    int added = 0;
    char idbuf[16];
    if (net_id < 0) {
        char *a_add[] = { "add_network", NULL };
        out[0] = 0;
        if (wpa_cli_run(a_add, out, sizeof(out), 2000) != 0) {
            snprintf(err, sizeof(err), "无法写入 WiFi 配置");
            goto fail;
        }
        int id = -1;
        char *p = out;
        while (*p) {
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p >= '0' && *p <= '9') {
                char *endp = NULL;
                long v = strtol(p, &endp, 10);
                if (endp && (*endp == '\0' || *endp == '\r' || *endp == '\n')) { id = (int)v; break; }
                p = endp;
            } else {
                while (*p && *p != '\n') p++;
            }
        }
        if (id < 0) {
            snprintf(err, sizeof(err), "无法创建 WiFi 配置");
            goto fail;
        }
        net_id = id;
        added = 1;
    }
    snprintf(idbuf, sizeof(idbuf), "%d", net_id);

    char qssid[300], qpass[300];
    wpa_quote(req->ssid, qssid, sizeof(qssid));
    if (wpa_set(idbuf, "ssid", qssid) != 0) {
        snprintf(err, sizeof(err), "设置 WiFi 名称失败");
        goto fail_remove;
    }
    if (req->pass[0]) {
        if (strlen(req->pass) < 8 || strlen(req->pass) > 63) {
            snprintf(err, sizeof(err), "密码长度需为 8~63 位");
            goto fail_remove;
        }
        wpa_quote(req->pass, qpass, sizeof(qpass));
        if (wpa_set(idbuf, "psk", qpass) != 0 ||
            wpa_set(idbuf, "key_mgmt", "WPA-PSK") != 0 ||
            wpa_set(idbuf, "proto", "WPA RSN") != 0 ||
            wpa_set(idbuf, "pairwise", "CCMP TKIP") != 0 ||
            wpa_set(idbuf, "group", "CCMP TKIP") != 0) {
            snprintf(err, sizeof(err), "设置 WiFi 密码失败");
            goto fail_remove;
        }
    } else if (!req->saved) {
        if (wpa_set(idbuf, "key_mgmt", "NONE") != 0) {
            snprintf(err, sizeof(err), "设置开放网络失败");
            goto fail_remove;
        }
    }
    wpa_set(idbuf, "priority", "10");
    wpa_set(idbuf, "scan_ssid", "1");
    {
        char *a_en[] = { "enable_network", idbuf, NULL };
        wpa_cli_run(a_en, out, sizeof(out), 1500);
        char *a_sel[] = { "select_network", idbuf, NULL };
        if (wpa_cli_run(a_sel, out, sizeof(out), 1500) != 0) {
            snprintf(err, sizeof(err), "无法选择 WiFi 网络");
            goto fail_remove;
        }
    }

    int assoc = 0;
    char last_state[64] = "";
    long long deadline = now_ms() + 22000;
    while (!g_stop && now_ms() < deadline) {
        char st[2048];
        st[0] = 0;
        char *a_st[] = { "status", NULL };
        if (wpa_cli_run(a_st, st, sizeof(st), 1500) == 0) {
            char *p = st;
            while (*p) {
                char *e = strchr(p, '\n');
                if (!e) e = p + strlen(p);
                if (strncmp(p, "wpa_state=", 10) == 0) {
                    size_t l = (size_t)(e - (p + 10));
                    if (l > 63) l = 63;
                    memcpy(last_state, p + 10, l);
                    last_state[l] = 0;
                    if (l > 0 && last_state[l - 1] == '\r') last_state[l - 1] = 0;
                    if (strcmp(last_state, "COMPLETED") == 0) assoc = 1;
                    break;
                }
                p = *e ? e + 1 : e;
            }
        }
        if (assoc) break;
        sleep_ms(300);
    }
    if (!assoc) {
        if (strcmp(last_state, "4WAY_HANDSHAKE") == 0)
            snprintf(err, sizeof(err), "密码错误或认证失败");
        else
            snprintf(err, sizeof(err), "连接失败（密码错误、信号弱或超时）");
        goto fail_remove;
    }

    {
        char *a_save[] = { "save_config", NULL };
        wpa_cli_run(a_save, out, sizeof(out), 2000);
    }
    char *a_flush[] = { "ip", "addr", "flush", "dev", "wlan0", NULL };
    run_cmd(a_flush);
    {
        char *a_wc[] = { "/bin/sh", "/opt/factorytest/wifi_connect.sh", NULL };
        run_capture(a_wc, out, sizeof(out), 32000);
    }
    char ip[32] = "";
    int conn = wifi_read_ip(ip, sizeof(ip));
    if (!conn) {
        long long ip_deadline = now_ms() + 6000;
        while (!g_stop && now_ms() < ip_deadline) {
            sleep_ms(400);
            conn = wifi_read_ip(ip, sizeof(ip));
            if (conn) break;
        }
    }
    if (!conn) {
        snprintf(err, sizeof(err), "已连接但获取 IP 失败，请重试");
        goto fail_remove;
    }
    pthread_mutex_lock(&g_wifi_mu);
    g_wifi_conn = 1;
    snprintf(g_wifi_ip, sizeof(g_wifi_ip), "%s", ip);
    pthread_mutex_unlock(&g_wifi_mu);
    broadcastf("{\"type\":\"wifi_link\",\"connected\":1,\"ip\":\"%s\"}", ip);
    wifi_connect_emit("ok", req->ssid, NULL, ip);
    hermes_net_wake();
    trigger_battery_upload();
    free(req);
    g_wifi_connect_busy = 0;
    return NULL;

fail_remove:
    if (added) {
        char *a_rm[] = { "remove_network", idbuf, NULL };
        wpa_cli_run(a_rm, out, sizeof(out), 1500);
    }
    {
        char *a_rec[] = { "reconfigure", NULL };
        wpa_cli_run(a_rec, out, sizeof(out), 1500);
    }
fail:
    wifi_connect_emit("fail", req->ssid, err[0] ? err : "连接失败", NULL);
    free(req);
    g_wifi_connect_busy = 0;
    return NULL;
}

static void wifi_connect_start(const char *ssid, const char *password, int secure, int saved) {
    if (g_wifi_connect_busy || g_stop) {
        wifi_connect_emit("fail", ssid, "正在连接其他网络，请稍候", NULL);
        return;
    }
    if (!ssid || !ssid[0] || strlen(ssid) > 64) {
        wifi_connect_emit("fail", ssid ? ssid : "", "WiFi 名称无效", NULL);
        return;
    }
    if (password && strlen(password) > 64) {
        wifi_connect_emit("fail", ssid, "密码过长", NULL);
        return;
    }
    WifiConnectReq *req = (WifiConnectReq *)calloc(1, sizeof(*req));
    if (!req) {
        wifi_connect_emit("fail", ssid, "内存不足", NULL);
        return;
    }
    snprintf(req->ssid, sizeof(req->ssid), "%s", ssid);
    if (password) snprintf(req->pass, sizeof(req->pass), "%s", password);
    req->secure = secure ? 1 : 0;
    req->saved = saved ? 1 : 0;
    g_wifi_connect_busy = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, wifi_connect_thread, req) == 0) {
        pthread_detach(th);
    } else {
        g_wifi_connect_busy = 0;
        free(req);
        wifi_connect_emit("fail", ssid, "启动连接线程失败", NULL);
    }
}

static void *wifi_disconnect_thread(void *arg) {
    (void)arg;
    char out[1024];
    char cur[64] = "";
    wifi_current_ssid(cur, sizeof(cur));
    int id = cur[0] ? wifi_find_network(cur) : -1;
    {
        char *a_disc[] = { "disconnect", NULL };
        wpa_cli_run(a_disc, out, sizeof(out), 2000);
    }
    if (id >= 0) {
        char idbuf[16];
        snprintf(idbuf, sizeof(idbuf), "%d", id);
        char *a_dis[] = { "disable_network", idbuf, NULL };
        wpa_cli_run(a_dis, out, sizeof(out), 1500);
    }
    {
        char *a_flush[] = { "ip", "addr", "flush", "dev", "wlan0", NULL };
        run_cmd(a_flush);
    }
    pthread_mutex_lock(&g_wifi_mu);
    g_wifi_conn = 0;
    g_wifi_ip[0] = 0;
    pthread_mutex_unlock(&g_wifi_mu);
    broadcastf("{\"type\":\"wifi_link\",\"connected\":0,\"ip\":\"\"}");
    wifi_connect_emit("disconnected", cur, "已断开 WiFi", NULL);
    g_wifi_connect_busy = 0;
    return NULL;
}

static void wifi_disconnect_start(void) {
    if (g_wifi_connect_busy || g_stop) {
        wifi_connect_emit("fail", "", "正在处理其他 WiFi 操作", NULL);
        return;
    }
    g_wifi_connect_busy = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, wifi_disconnect_thread, NULL) == 0) {
        pthread_detach(th);
    } else {
        g_wifi_connect_busy = 0;
        wifi_connect_emit("fail", "", "启动断开线程失败", NULL);
    }
}

typedef struct WifiForgetReq {
    char ssid[128];
} WifiForgetReq;

static void wifi_forget_emit(const char *state, const char *ssid, const char *message) {
    char buf[768];
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
                            "{\"type\":\"wifi_forget_status\",\"state\":\"%s\",\"ssid\":", state);
    pos = jappend_quoted(buf, sizeof(buf), pos, ssid ? ssid : "");
    if (message && message[0]) {
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, ",\"message\":");
        pos = jappend_quoted(buf, sizeof(buf), pos, message);
    }
    snprintf(buf + pos, sizeof(buf) - pos, "}");
    ws_send_text(buf);
}

static void *wifi_forget_thread(void *arg) {
    WifiForgetReq *req = (WifiForgetReq *)arg;
    char out[1024];
    char cur[64] = "";
    wifi_current_ssid(cur, sizeof(cur));
    int id = wifi_find_network(req->ssid);
    if (id < 0) {
        wifi_forget_emit("fail", req->ssid, "未找到该已保存网络");
        free(req);
        g_wifi_connect_busy = 0;
        return NULL;
    }
    int was_conn = cur[0] && strcmp(cur, req->ssid) == 0;
    char idbuf[16];
    snprintf(idbuf, sizeof(idbuf), "%d", id);
    if (was_conn) {
        char *a_disc[] = { "disconnect", NULL };
        wpa_cli_run(a_disc, out, sizeof(out), 2000);
    }
    char *a_rm[] = { "remove_network", idbuf, NULL };
    int rc = wpa_cli_run(a_rm, out, sizeof(out), 2000);
    if (rc != 0 || strstr(out, "FAIL")) {
        wifi_forget_emit("fail", req->ssid, "删除已保存网络失败");
        free(req);
        g_wifi_connect_busy = 0;
        return NULL;
    }
    {
        char *a_save[] = { "save_config", NULL };
        wpa_cli_run(a_save, out, sizeof(out), 2000);
    }
    if (was_conn) {
        char *a_flush[] = { "ip", "addr", "flush", "dev", "wlan0", NULL };
        run_cmd(a_flush);
        pthread_mutex_lock(&g_wifi_mu);
        g_wifi_conn = 0;
        g_wifi_ip[0] = 0;
        pthread_mutex_unlock(&g_wifi_mu);
        broadcastf("{\"type\":\"wifi_link\",\"connected\":0,\"ip\":\"\"}");
    }
    wifi_forget_emit("ok", req->ssid, was_conn ? "已忘记并断开 WiFi" : "已忘记该网络");
    free(req);
    g_wifi_connect_busy = 0;
    return NULL;
}

static void wifi_forget_start(const char *ssid) {
    if (g_wifi_connect_busy || g_stop) {
        wifi_forget_emit("fail", ssid, "正在处理其他 WiFi 操作");
        return;
    }
    WifiForgetReq *req = (WifiForgetReq *)calloc(1, sizeof(*req));
    if (!req) {
        wifi_forget_emit("fail", ssid, "内存不足");
        return;
    }
    snprintf(req->ssid, sizeof(req->ssid), "%s", ssid);
    g_wifi_connect_busy = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, wifi_forget_thread, req) == 0) {
        pthread_detach(th);
    } else {
        g_wifi_connect_busy = 0;
        free(req);
        wifi_forget_emit("fail", ssid, "启动忘记线程失败");
    }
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
    backlight_init();
    volume_init();
    hermes_net_wake();
    fprintf(stderr, "[helper] factorytestd starting on 127.0.0.1:%d\n", WS_PORT);

    for (size_t i = 0; i < sizeof(KEY_DEVS) / sizeof(KEY_DEVS[0]); i++) {
        pthread_t th;
        if (pthread_create(&th, NULL, key_thread, (void *)&KEY_DEVS[i]) == 0) {
            pthread_detach(th);
        }
    }

    pthread_t lock_wd_th;
    if (pthread_create(&lock_wd_th, NULL, lock_watchdog_thread, NULL) == 0) {
        pthread_detach(lock_wd_th);
    }

    pthread_t audio_th;
    int audio_ok = (pthread_create(&audio_th, NULL, audio_thread, NULL) == 0);
    if (audio_ok) pthread_detach(audio_th);

    pthread_t power_th;
    if (pthread_create(&power_th, NULL, power_thread, NULL) == 0) {
        pthread_detach(power_th);
    }

    pthread_t wifi_th;
    if (pthread_create(&wifi_th, NULL, wifi_monitor_thread, NULL) == 0) {
        pthread_detach(wifi_th);
    }

    activity_ping(); /* start unlocked auto-lock countdown */
    ws_server_loop();

    g_cam_stop = 1;
    for (int i = 0; i < 100 && g_cam_busy; i++) sleep_ms(10);
    g_mic_wanted = 0;
    g_stop = 1;
    led_set(0);
    return 0;
}