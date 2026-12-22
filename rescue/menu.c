/* TR205 Rescue Recovery menu: framebuffer UI + hardware keys + rootfs restore */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/syscall.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <signal.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/fs.h>

#include "menu_font.h"

#define IMG_PATH    "/mnt/sdcard/tr205/rootfs_good.img"
#define IMG_GZ_PATH "/mnt/sdcard/tr205/rootfs_good.img.gz"
#define DST_DEV    "/dev/mmcblk1p8"
#define ROOTFS_MP  "/mnt/rootfs"
#define CHUNK_SIZE (1u << 20)
#define SPLASH_BMP "/etc/tr205_rescue_logo.bmp"

typedef struct { uint8_t r, g, b; } Color;
#define C_BG        ((Color){6, 7, 10})
#define C_TITLEBG   ((Color){11, 22, 18})
#define C_CARD      ((Color){17, 22, 31})
#define C_CARD_SEL  ((Color){18, 51, 38})
#define C_BORDER    ((Color){32, 39, 54})
#define C_ACCENT    ((Color){46, 204, 143})
#define C_TEXT      ((Color){230, 236, 245})
#define C_MUTED     ((Color){126, 138, 158})
#define C_AMBER     ((Color){245, 184, 65})
#define C_RED       ((Color){235, 87, 87})

static int fb_fd = -1;
static uint8_t *fb_mem = NULL;
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
static int SCR_W = 170, SCR_H = 320;

static uint32_t pack_color(Color c) {
    uint32_t v = 0;
    v |= ((uint32_t)(c.r >> (8 - vinfo.red.length)) & ((1u << vinfo.red.length) - 1)) << vinfo.red.offset;
    v |= ((uint32_t)(c.g >> (8 - vinfo.green.length)) & ((1u << vinfo.green.length) - 1)) << vinfo.green.offset;
    v |= ((uint32_t)(c.b >> (8 - vinfo.blue.length)) & ((1u << vinfo.blue.length) - 1)) << vinfo.blue.offset;
    return v;
}

static int fb_init(void) {
    for (int try = 0; try < 25; try++) {
        fb_fd = open("/dev/fb0", O_RDWR);
        if (fb_fd >= 0) break;
        usleep(200000);
    }
    if (fb_fd < 0) { fprintf(stderr, "menu: open /dev/fb0 failed: %s\n", strerror(errno)); return -1; }
    if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(fb_fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        fprintf(stderr, "menu: fb ioctl failed: %s\n", strerror(errno));
        return -1;
    }
    if (vinfo.bits_per_pixel != 32) {
        fprintf(stderr, "menu: unsupported bpp %u\n", vinfo.bits_per_pixel);
        return -1;
    }
    SCR_W = vinfo.xres; SCR_H = vinfo.yres;
    fb_mem = mmap(NULL, finfo.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb_mem == MAP_FAILED) { fb_mem = NULL; fprintf(stderr, "menu: mmap fb failed\n"); return -1; }
    fprintf(stderr, "menu: fb %dx%d bpp=%u stride=%u\n", SCR_W, SCR_H, vinfo.bits_per_pixel, finfo.line_length);
    return 0;
}

static inline void fb_put(int x, int y, uint32_t v) {
    if (!fb_mem || x < 0 || y < 0 || x >= SCR_W || y >= SCR_H) return;
    *(uint32_t *)(fb_mem + (size_t)y * finfo.line_length + (size_t)x * 4) = v;
}

static inline uint32_t fb_get(int x, int y) {
    return *(uint32_t *)(fb_mem + (size_t)y * finfo.line_length + (size_t)x * 4);
}

static void fill_rect(int x, int y, int w, int h, Color c) {
    uint32_t v = pack_color(c);
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) fb_put(i, j, v);
}

static void draw_rect(int x, int y, int w, int h, Color c, int t) {
    fill_rect(x, y, w, t, c);
    fill_rect(x, y + h - t, w, t, c);
    fill_rect(x, y + t, t, h - 2 * t, c);
    fill_rect(x + w - t, y + t, t, h - 2 * t, c);
}

static void blend_px(int x, int y, Color c, uint8_t a) {
    if (!fb_mem || x < 0 || y < 0 || x >= SCR_W || y >= SCR_H || a == 0) return;
    uint32_t v = fb_get(x, y);
    int br = (v >> vinfo.red.offset) & ((1u << vinfo.red.length) - 1);
    int bg = (v >> vinfo.green.offset) & ((1u << vinfo.green.length) - 1);
    int bb = (v >> vinfo.blue.offset) & ((1u << vinfo.blue.length) - 1);
    int r = (br * (255 - a) + c.r * a + 127) / 255;
    int g = (bg * (255 - a) + c.g * a + 127) / 255;
    int b = (bb * (255 - a) + c.b * a + 127) / 255;
    Color o = { (uint8_t)r, (uint8_t)g, (uint8_t)b };
    fb_put(x, y, pack_color(o));
}

static const UiGlyph *find_glyph(const UiFont *f, uint32_t cp) {
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->glyphs[mid].cp == cp) return &f->glyphs[mid];
        if (f->glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

static int utf8_decode(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    uint32_t cp = *s++;
    if (cp < 0x80) { *p = (const char *)s; return (int)cp; }
    if ((cp & 0xE0) == 0xC0) { cp = ((cp & 0x1F) << 6) | (*s++ & 0x3F); }
    else if ((cp & 0xF0) == 0xE0) { cp = ((cp & 0x0F) << 12) | ((s[0] & 0x3F) << 6) | (s[1] & 0x3F); s += 2; }
    else if ((cp & 0xF8) == 0xF0) { cp = ((cp & 0x07) << 18) | ((s[0] & 0x3F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F); s += 3; }
    *p = (const char *)s;
    return (int)cp;
}

static int draw_text(const UiFont *f, int x, int y, Color c, const char *s) {
    while (*s) {
        const char *prev = s;
        int cp = utf8_decode(&s);
        const UiGlyph *g = find_glyph(f, (uint32_t)cp);
        if (!g) g = find_glyph(f, '?');
        if (!g) continue;
        if (cp != ' ') {
            for (int j = 0; j < g->h; j++)
                for (int i = 0; i < g->w; i++) {
                    uint8_t a = g->px[j * g->w + i];
                    if (a) blend_px(x + i, y + j, c, a);
                }
        }
        int adv = g->w + (f == &font_title ? 1 : 1);
        x += adv;
        (void)prev;
    }
    return x;
}

static int text_width(const UiFont *f, const char *s) {
    int w = 0;
    while (*s) {
        int cp = utf8_decode(&s);
        const UiGlyph *g = find_glyph(f, (uint32_t)cp);
        if (!g) g = find_glyph(f, '?');
        if (g) w += g->w + 1;
    }
    return w > 0 ? w - 1 : 0;
}

static void draw_text_center(const UiFont *f, int y, Color c, const char *s) {
    int w = text_width(f, s);
    int x = (SCR_W - w) / 2;
    if (x < 2) x = 2;
    draw_text(f, x, y, c, s);
}

/* ---------------- splash ---------------- */
static void show_splash(int ms) {
    int fd = open(SPLASH_BMP, O_RDONLY);
    if (fd < 0) { fprintf(stderr, "menu: no splash file %s\n", SPLASH_BMP); return; }
    uint8_t hdr[54];
    if (read(fd, hdr, 54) != 54 || hdr[0] != 'B' || hdr[1] != 'M') {
        fprintf(stderr, "menu: bad splash bmp\n");
        close(fd);
        return;
    }
    int32_t bw = *(int32_t *)(hdr + 18);
    int32_t bh = *(int32_t *)(hdr + 22);
    uint16_t bpp = *(uint16_t *)(hdr + 28);
    uint32_t dataoff = *(uint32_t *)(hdr + 10);
    int topdown = bh < 0;
    if (topdown) bh = -bh;
    if (bpp != 24 || bw != SCR_W || bh != SCR_H) {
        fprintf(stderr, "menu: unsupported splash bmp %dx%d bpp=%u\n", bw, bh, bpp);
        close(fd);
        return;
    }
    size_t stride = ((size_t)bw * 3 + 3) & ~(size_t)3;
    uint8_t *row = malloc(stride);
    if (!row) { close(fd); return; }
    if (lseek(fd, (off_t)dataoff, SEEK_SET) < 0) { free(row); close(fd); return; }
    for (int y = 0; y < bh; y++) {
        if (read(fd, row, stride) != (ssize_t)stride) break;
        int dy = topdown ? y : (bh - 1 - y);
        for (int x = 0; x < bw; x++) {
            Color c = { row[x * 3 + 2], row[x * 3 + 1], row[x * 3 + 0] };
            fb_put(x, dy, pack_color(c));
        }
    }
    free(row);
    close(fd);
    fprintf(stderr, "menu: splash shown %d ms\n", ms);
    if (ms > 0) usleep((useconds_t)ms * 1000);
}

/* ---------------- input ---------------- */
#define MAX_EV 16
static int evfds[MAX_EV];
static char evpaths[MAX_EV][32];
static int nev = 0;

static int ev_already_open(const char *path) {
    for (int i = 0; i < nev; i++) if (strcmp(evpaths[i], path) == 0) return 1;
    return 0;
}

static void input_scan(void) {
    int added = 0;
    for (int i = 0; i < 24 && nev < MAX_EV; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        if (ev_already_open(path)) continue;
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        unsigned long bits[(EV_KEY + 1 + 7) / 8] = {0};
        if (ioctl(fd, EVIOCGBIT(0, sizeof(bits)), bits) == 0) {
            if (!(bits[EV_KEY / (8 * sizeof(long))] & (1UL << (EV_KEY % (8 * sizeof(long)))))) {
                close(fd); continue;
            }
        }
        evfds[nev] = fd;
        strncpy(evpaths[nev], path, sizeof(evpaths[0]) - 1);
        nev++;
        added = 1;
        char name[64] = "?";
        ioctl(fd, EVIOCGNAME(sizeof(name)), name);
        fprintf(stderr, "menu: input %s (%s)\n", path, name);
    }
    if (added) { /* keep stderr unbuffered */ }
}

static void input_init(void) {
    input_scan();
    if (!nev) fprintf(stderr, "menu: no key input devices found\n");
}

static void ev_remove(int idx) {
    close(evfds[idx]);
    for (int j = idx; j < nev - 1; j++) {
        evfds[j] = evfds[j + 1];
        memcpy(evpaths[j], evpaths[j + 1], sizeof(evpaths[0]));
    }
    if (nev > 0) nev--;
}

/* returns 1=up/prev, 2=down/next, 3=confirm, 0=timeout */
static int input_wait_key(int timeout_ms) {
    input_scan();
    if (!nev) { usleep(200000); return 0; }
    struct pollfd pf[MAX_EV];
    for (int i = 0; i < nev; i++) { pf[i].fd = evfds[i]; pf[i].events = POLLIN; }
    int wait = timeout_ms;
    if (wait < 0 || wait > 300) wait = 300;
    int r = poll(pf, nev, wait);
    if (r <= 0) return 0;
    for (int i = 0; i < nev; i++) {
        if (pf[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "menu: input %s gone\n", evpaths[i]);
            ev_remove(i);
            i--;
            continue;
        }
        if (!(pf[i].revents & POLLIN)) continue;
        struct input_event evs[16];
        ssize_t n;
        int drop = 0;
        while ((n = read(pf[i].fd, evs, sizeof(evs))) > 0) {
            int cnt = (int)(n / sizeof(struct input_event));
            for (int k = 0; k < cnt; k++) {
                struct input_event *e = &evs[k];
                if (e->type != EV_KEY || e->value != 1) continue;
                if (e->code == KEY_VOLUMEUP) { fprintf(stderr, "menu: key VOL+\n"); return 1; }
                if (e->code == KEY_VOLUMEDOWN) { fprintf(stderr, "menu: key VOL-\n"); return 2; }
                if (e->code == KEY_POWER || e->code == KEY_ENTER) { fprintf(stderr, "menu: key POWER/ENTER\n"); return 3; }
            }
        }
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) drop = 1;
        if (drop) {
            fprintf(stderr, "menu: input %s closed\n", evpaths[i]);
            ev_remove(i);
            i--;
        }
    }
    return 0;
}

/* ---------------- actions ---------------- */
static void log_msg(const char *s) { fprintf(stderr, "menu: %s\n", s); }

static void do_reboot(void) {
    log_msg("reboot");
    sync(); sync();
    syscall(SYS_reboot, 0xfee1dead, 672274793, 0x01234567, NULL);
    system("/sbin/reboot");
}

static void do_poweroff(void) {
    log_msg("poweroff");
    sync(); sync();
    syscall(SYS_reboot, 0xfee1dead, 672274793, 0x4321fedc, NULL);
    system("/sbin/poweroff");
}

typedef struct {
    int exists;
    int ext4_ok;
    int is_gz;
    uint64_t size;   /* uncompressed size */
    uint64_t stored; /* size on disk */
    time_t mtime;
} ImgInfo;

static uint64_t part_size(void) {
    int fd = open(DST_DEV, O_RDONLY);
    if (fd < 0) return 0;
    uint64_t sz = 0;
    ioctl(fd, BLKGETSIZE64, &sz);
    close(fd);
    return sz;
}

static ImgInfo probe_image(void) {
    ImgInfo ii;
    memset(&ii, 0, sizeof(ii));
    struct stat st;
    uint64_t ps = part_size();

    if (stat(IMG_GZ_PATH, &st) == 0) {
        ii.exists = 1;
        ii.is_gz = 1;
        ii.stored = (uint64_t)st.st_size;
        ii.mtime = st.st_mtime;
        int fd = open(IMG_GZ_PATH, O_RDONLY);
        if (fd >= 0) {
            unsigned char hdr[2] = {0, 0};
            uint32_t isize = 0;
            int ok = 0;
            if (pread(fd, hdr, 2, 0) == 2 && hdr[0] == 0x1f && hdr[1] == 0x8b) {
                if (lseek(fd, -4, SEEK_END) >= 0 && read(fd, &isize, 4) == 4) {
                    ii.size = isize;
                    if (ps == 0 || (uint64_t)isize == ps) ok = 1;
                }
            }
            ii.ext4_ok = ok;
            close(fd);
        }
        return ii;
    }

    if (stat(IMG_PATH, &st) == 0) {
        ii.exists = 1;
        ii.size = (uint64_t)st.st_size;
        ii.stored = ii.size;
        ii.mtime = st.st_mtime;
        int fd = open(IMG_PATH, O_RDONLY);
        if (fd >= 0) {
            uint16_t magic = 0;
            if (pread(fd, &magic, 2, 1024 + 56) == 2 && magic == 0xEF53 &&
                (ps == 0 || ii.size == ps)) ii.ext4_ok = 1;
            close(fd);
        }
    }
    return ii;
}

static void draw_title(const char *title) {
    fill_rect(0, 0, SCR_W, 42, C_TITLEBG);
    fill_rect(0, 42, SCR_W, 2, C_ACCENT);
    draw_text_center(&font_title, 7, C_ACCENT, title);
}

static void draw_footer(void) {
    draw_text_center(&font_small, 276, C_MUTED, "音量+/- 选择");
    draw_text_center(&font_small, 296, C_MUTED, "电源键 确认");
}

/* ---------------- screens ---------------- */
enum { SCR_MENU, SCR_CONFIRM, SCR_RESTORE, SCR_DONE, SCR_ERROR };
static int screen = SCR_MENU;
static int menu_sel = 0;
static int confirm_sel = 0; /* 0 = cancel, 1 = confirm */
static const char *error_reason = "";

#define MENU_N 3
static const char *menu_items[MENU_N] = { "恢复预存系统", "重启系统", "关机" };

static void draw_menu(void) {
    fill_rect(0, 0, SCR_W, SCR_H, C_BG);
    draw_title("TR205 救援模式");

    ImgInfo ii = probe_image();
    int y = 56;
    int heights[MENU_N] = { 68, 56, 56 };
    for (int i = 0; i < MENU_N; i++) {
        int h = heights[i];
        int x = 8, w = SCR_W - 16;
        int sel = (menu_sel == i);
        fill_rect(x, y, w, h, sel ? C_CARD_SEL : C_CARD);
        draw_rect(x, y, w, h, sel ? C_ACCENT : C_BORDER, 1);
        if (sel) fill_rect(x + 1, y + 1, 4, h - 2, C_ACCENT);
        int ty = y + (i == 0 ? 8 : 16);
        Color tc = sel ? C_TEXT : ((i == 0 && !ii.exists) ? C_MUTED : C_TEXT);
        draw_text_center(&font_body, ty, tc, menu_items[i]);

        if (i == 0) {
            int sy = y + 40;
            if (!ii.exists) {
                draw_text_center(&font_small, sy, C_RED, "未找到镜像");
            } else {
                char info[96];
                snprintf(info, sizeof(info), "%s", ii.is_gz ? "rootfs_good.img.gz" : "rootfs_good.img");
                draw_text_center(&font_small, sy, ii.ext4_ok ? C_MUTED : C_RED, info);
            }
        }
        y += h + 8;
    }
    draw_footer();
}

static void draw_confirm(void) {
    fill_rect(0, 0, SCR_W, SCR_H, C_BG);
    draw_title("确认操作");
    ImgInfo ii = probe_image();

    draw_text_center(&font_body, 66, C_TEXT, "恢复预存系统？");
    char line[128];
    snprintf(line, sizeof(line), "%s", ii.is_gz ? "rootfs_good.img.gz" : "rootfs_good.img");
    draw_text_center(&font_small, 104, C_MUTED, line);
    struct tm tmv;
    localtime_r(&ii.mtime, &tmv);
    char info[128];
    snprintf(info, sizeof(info), "%llu MB  %02d-%02d %02d:%02d",
             (unsigned long long)(ii.size / (1024 * 1024)),
             tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min);
    draw_text_center(&font_small, 124, C_MUTED, info);
    if (ii.is_gz) {
        char gzline[64];
        snprintf(gzline, sizeof(gzline), "gz: %llu MB", (unsigned long long)(ii.stored / (1024 * 1024)));
        draw_text_center(&font_small, 142, C_MUTED, gzline);
    }

    const char *opts[2] = { "取消", "确认" };
    int bw = 72, bh = 52, by = 196;
    for (int i = 0; i < 2; i++) {
        int bx = i == 0 ? 10 : (SCR_W - 10 - bw);
        int sel = (confirm_sel == i);
        fill_rect(bx, by, bw, bh, sel ? C_CARD_SEL : C_CARD);
        draw_rect(bx, by, bw, bh, sel ? C_ACCENT : C_BORDER, 1);
        int tw = text_width(&font_body, opts[i]);
        draw_text(&font_body, bx + (bw - tw) / 2, by + 14, sel ? C_TEXT : C_MUTED, opts[i]);
    }
    draw_footer();
}

static void draw_progress(uint64_t done, uint64_t total) {
    fill_rect(0, 0, SCR_W, SCR_H, C_BG);
    draw_title("TR205 救援模式");
    draw_text_center(&font_body, 70, C_TEXT, "正在恢复系统");
    draw_text_center(&font_body, 102, C_RED, "请勿断电");

    int bx = 15, by = 150, bw = SCR_W - 30, bh = 20;
    draw_rect(bx, by, bw, bh, C_ACCENT, 1);
    int pct = total ? (int)((done * 100) / total) : 0;
    if (pct > 100) pct = 100;
    int fillw = ((bw - 4) * pct) / 100;
    fill_rect(bx + 2, by + 2, fillw, bh - 4, C_ACCENT);

    char line[64];
    snprintf(line, sizeof(line), "%d%%", pct);
    draw_text_center(&font_body, 184, C_TEXT, line);
    snprintf(line, sizeof(line), "%llu / %llu MB",
             (unsigned long long)(done / (1024 * 1024)),
             (unsigned long long)(total / (1024 * 1024)));
    draw_text_center(&font_small, 220, C_MUTED, line);
}

static void draw_done(uint64_t total) {
    fill_rect(0, 0, SCR_W, SCR_H, C_BG);
    draw_title("TR205 救援模式");
    draw_text_center(&font_body, 90, C_ACCENT, "恢复完成");
    char line[64];
    snprintf(line, sizeof(line), "%llu MB", (unsigned long long)(total / (1024 * 1024)));
    draw_text_center(&font_small, 130, C_MUTED, line);
    draw_text_center(&font_body, 232, C_TEXT, "按电源键重启");
}

static void draw_error(void) {
    fill_rect(0, 0, SCR_W, SCR_H, C_BG);
    draw_title("TR205 救援模式");
    draw_text_center(&font_body, 82, C_RED, "恢复失败");
    draw_text_center(&font_body, 122, C_TEXT, error_reason);
    draw_text_center(&font_body, 232, C_TEXT, "按电源键返回");
}

static const char *do_restore(uint64_t *written_out) {
    *written_out = 0;
    ImgInfo ii = probe_image();
    if (!ii.exists) return "未找到镜像";
    if (!ii.ext4_ok) return "镜像大小异常";
    uint64_t dsize = part_size();
    if (dsize == 0) return "打开失败";

    const char *srcpath = ii.is_gz ? IMG_GZ_PATH : IMG_PATH;
    int sfd = open(srcpath, O_RDONLY);
    if (sfd < 0) return "打开失败";
    if (!ii.is_gz) {
        struct stat st;
        if (fstat(sfd, &st) != 0 || (uint64_t)st.st_size != dsize) { close(sfd); return "镜像大小异常"; }
    } else {
        unsigned char hdr[2];
        if (pread(sfd, hdr, 2, 0) != 2 || hdr[0] != 0x1f || hdr[1] != 0x8b) { close(sfd); return "镜像格式错误"; }
    }

    if (umount(ROOTFS_MP) < 0 && errno != EINVAL && errno != ENOENT) {
        fprintf(stderr, "menu: umount %s failed: %s\n", ROOTFS_MP, strerror(errno));
        close(sfd);
        return "卸载失败";
    }
    int dfd = open(DST_DEV, O_WRONLY);
    if (dfd < 0) { fprintf(stderr, "menu: open %s failed: %s\n", DST_DEV, strerror(errno)); close(sfd); return "打开失败"; }
    uint8_t *buf = malloc(CHUNK_SIZE);
    if (!buf) { close(sfd); close(dfd); return "打开失败"; }

    int stream_fd = -1;
    pid_t child = -1;
    if (ii.is_gz) {
        int pfd[2];
        if (pipe(pfd) < 0) { free(buf); close(sfd); close(dfd); return "打开失败"; }
        child = fork();
        if (child < 0) { close(pfd[0]); close(pfd[1]); free(buf); close(sfd); close(dfd); return "打开失败"; }
        if (child == 0) {
            close(pfd[0]);
            dup2(pfd[1], STDOUT_FILENO);
            close(pfd[1]);
            int e = open("/tmp/gzip.err", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (e >= 0) { dup2(e, STDERR_FILENO); close(e); }
            execl("/bin/gzip", "gzip", "-dc", srcpath, (char *)NULL);
            _exit(127);
        }
        close(pfd[1]);
        close(sfd);
        stream_fd = pfd[0];
    } else {
        stream_fd = sfd;
    }

    uint64_t total = dsize;
    fprintf(stderr, "menu: restore (%s) src=%llu bytes stored=%llu bytes dst=%llu bytes\n",
            ii.is_gz ? "gz" : "raw",
            (unsigned long long)ii.size, (unsigned long long)ii.stored, (unsigned long long)dsize);

    const char *reason = "写入失败";
    uint64_t done = 0;
    int err = 0;
    int magic_checked = 0;
    struct timespec last = {0, 0};
    draw_progress(0, total);

    while (!err) {
        size_t want = CHUNK_SIZE;
        if (total - done < want) want = (size_t)(total - done);
        size_t got = 0;
        while (got < want) {
            ssize_t n = read(stream_fd, buf + got, want - got);
            if (n < 0) {
                if (errno == EINTR) continue;
                err = 1;
                break;
            }
            if (n == 0) break;
            got += (size_t)n;
            if (!magic_checked && got >= 1082) {
                if (buf[1024 + 56] != 0x53 || buf[1024 + 57] != 0xEF) {
                    reason = "镜像格式错误";
                    err = 1;
                    break;
                }
                magic_checked = 1;
            }
        }
        if (err) break;
        if (got == 0) break;
        if (!magic_checked) { reason = "镜像格式错误"; err = 1; break; }
        size_t off = 0;
        while (off < got) {
            ssize_t w = write(dfd, buf + off, got - off);
            if (w < 0) {
                if (errno == EINTR) continue;
                err = 1;
                break;
            }
            off += (size_t)w;
        }
        if (err) break;
        done += got;
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long ms = (now.tv_sec - last.tv_sec) * 1000 + (now.tv_nsec - last.tv_nsec) / 1000000;
        if (ms >= 120 || done >= total) {
            draw_progress(done, total);
            last = now;
        }
        if (got < want) break;
    }

    if (ii.is_gz) {
        close(stream_fd);
        if (err && child > 0) kill(child, SIGKILL);
        int st = 0;
        waitpid(child, &st, 0);
        if (!err && (!WIFEXITED(st) || WEXITSTATUS(st) != 0)) {
            fprintf(stderr, "menu: gzip exited status=%d\n", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
            reason = "镜像格式错误";
            err = 1;
        }
    } else {
        close(sfd);
    }
    free(buf);
    if (!err && done != total) { reason = "镜像大小异常"; err = 1; }
    if (fsync(dfd) < 0) { err = 1; reason = "写入失败"; }
    close(dfd);
    sync();
    *written_out = done;
    if (err) {
        fprintf(stderr, "menu: restore failed (%s) at %llu/%llu\n", reason,
                (unsigned long long)done, (unsigned long long)total);
        return reason;
    }
    fprintf(stderr, "menu: restore complete %llu bytes\n", (unsigned long long)done);
    return NULL;
}

int main(int argc, char **argv) {
    setbuf(stdout, NULL);
    setbuf(stderr, NULL);
    if (argc > 1 && strcmp(argv[1], "--splash-test") == 0) {
        if (fb_init() < 0) return 1;
        show_splash(4000);
        return 0;
    }
    fprintf(stderr, "=== TR205 rescue menu started ===\n");
    if (fb_init() < 0) return 1;
    show_splash(2000);
    input_init();
    draw_menu();

    for (;;) {
        int key = input_wait_key(-1);
        if (!key) continue;
        switch (screen) {
        case SCR_MENU:
            if (key == 1) { if (menu_sel > 0) menu_sel--; draw_menu(); }
            else if (key == 2) { if (menu_sel < MENU_N - 1) menu_sel++; draw_menu(); }
            else if (key == 3) {
                if (menu_sel == 0) {
                    ImgInfo ii = probe_image();
                    if (!ii.exists) {
                        error_reason = "未找到镜像";
                        screen = SCR_ERROR; draw_error();
                    } else if (!ii.ext4_ok) {
                        error_reason = "镜像格式错误";
                        screen = SCR_ERROR; draw_error();
                    } else {
                        confirm_sel = 0;
                        screen = SCR_CONFIRM; draw_confirm();
                    }
                } else if (menu_sel == 1) {
                    do_reboot();
                } else {
                    do_poweroff();
                }
            }
            break;
        case SCR_CONFIRM:
            if (key == 1 || key == 2) { confirm_sel = 1 - confirm_sel; draw_confirm(); }
            else if (key == 3) {
                if (confirm_sel == 0) { screen = SCR_MENU; draw_menu(); }
                else {
                    screen = SCR_RESTORE;
                    uint64_t written = 0;
                    const char *err = do_restore(&written);
                    if (err) { error_reason = err; screen = SCR_ERROR; draw_error(); }
                    else { screen = SCR_DONE; draw_done(written); }
                }
            }
            break;
        case SCR_DONE:
            if (key == 3) do_reboot();
            break;
        case SCR_ERROR:
            if (key == 3) { screen = SCR_MENU; draw_menu(); }
            break;
        default:
            break;
        }
    }
    return 0;
}
