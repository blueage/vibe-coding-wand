/* Trigger a Rockchip reboot-mode reboot from a normal (root) ADB shell.
 * Usage: rkloader [loader|recovery|fastboot|normal]
 * Requires uid 0 (CAP_SYS_BOOT); the rockchip reboot-mode driver maps
 * "loader" to the syscon magic that makes U-Boot enter rockusb Loader mode.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/syscall.h>

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "loader";
    sync();
    long r = syscall(SYS_reboot, 0xfee1dead, 672274793, 0xa1b2c3d4, mode);
    fprintf(stderr, "reboot(%s) failed: %s (ret=%ld)\n", mode, strerror(errno), r);
    return 1;
}
