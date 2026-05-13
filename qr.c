#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "qrcodegen.h"

static char temp_path[PATH_MAX];
static volatile sig_atomic_t child_pid = -1;

static void cleanup_temp(void) {
    if (temp_path[0] != '\0') {
        unlink(temp_path);
        temp_path[0] = '\0';
    }
}

static void handle_signal(int sig) {
    pid_t pid = (pid_t)child_pid;
    if (pid > 0) {
        kill(pid, sig);
    }
    cleanup_temp();
    signal(sig, SIG_DFL);
    raise(sig);
}

static void write_u16_le(FILE *fp, uint16_t value) {
    fputc((int)(value & 0xFF), fp);
    fputc((int)((value >> 8) & 0xFF), fp);
}

static void write_u32_le(FILE *fp, uint32_t value) {
    fputc((int)(value & 0xFF), fp);
    fputc((int)((value >> 8) & 0xFF), fp);
    fputc((int)((value >> 16) & 0xFF), fp);
    fputc((int)((value >> 24) & 0xFF), fp);
}

static void write_i32_le(FILE *fp, int32_t value) {
    write_u32_le(fp, (uint32_t)value);
}

static bool write_qr_bmp(const char *path, const uint8_t qrcode[]) {
    const int qr_size = qrcodegen_getSize(qrcode);
    const int quiet_zone = 4;
    const int modules = qr_size + quiet_zone * 2;

    int scale = 900 / modules;
    if (scale < 4) scale = 4;
    if (scale > 20) scale = 20;

    const int width = modules * scale;
    const int height = width;
    const int row_stride = (width * 3 + 3) & ~3;
    const uint32_t pixel_bytes = (uint32_t)row_stride * (uint32_t)height;
    const uint32_t file_size = 14u + 40u + pixel_bytes;

    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        perror(path);
        return false;
    }

    // BMP file header
    fputc('B', fp);
    fputc('M', fp);
    write_u32_le(fp, file_size);
    write_u16_le(fp, 0);
    write_u16_le(fp, 0);
    write_u32_le(fp, 14u + 40u);

    // BITMAPINFOHEADER
    write_u32_le(fp, 40u);                 // header size
    write_i32_le(fp, width);
    write_i32_le(fp, height);              // positive = bottom-up rows
    write_u16_le(fp, 1);                   // planes
    write_u16_le(fp, 24);                  // bits per pixel
    write_u32_le(fp, 0);                   // BI_RGB (no compression)
    write_u32_le(fp, pixel_bytes);
    write_i32_le(fp, 2835);                // 72 DPI-ish
    write_i32_le(fp, 2835);
    write_u32_le(fp, 0);
    write_u32_le(fp, 0);

    uint8_t *row = malloc((size_t)row_stride);
    if (row == NULL) {
        fclose(fp);
        fprintf(stderr, "qr: out of memory\n");
        return false;
    }

    for (int out_y = height - 1; out_y >= 0; out_y--) {
        const int module_y = out_y / scale - quiet_zone;

        for (int out_x = 0; out_x < width; out_x++) {
            const int module_x = out_x / scale - quiet_zone;
            bool dark = false;
            if (0 <= module_x && module_x < qr_size &&
                    0 <= module_y && module_y < qr_size) {
                dark = qrcodegen_getModule(qrcode, module_x, module_y);
            }

            const uint8_t value = dark ? 0 : 255;
            const int offset = out_x * 3;
            row[offset + 0] = value;  // blue
            row[offset + 1] = value;  // green
            row[offset + 2] = value;  // red
        }
        for (int i = width * 3; i < row_stride; i++) {
            row[i] = 0;
        }

        if (fwrite(row, 1, (size_t)row_stride, fp) != (size_t)row_stride) {
            perror(path);
            free(row);
            fclose(fp);
            return false;
        }
    }

    free(row);
    if (fclose(fp) != 0) {
        perror(path);
        return false;
    }
    return true;
}

static char *join_args(int argc, char **argv) {
    size_t len = 0;
    for (int i = 1; i < argc; i++) {
        len += strlen(argv[i]);
        if (i + 1 < argc) len++;
    }

    char *text = malloc(len + 1);
    if (text == NULL) return NULL;

    char *p = text;
    for (int i = 1; i < argc; i++) {
        size_t part_len = strlen(argv[i]);
        memcpy(p, argv[i], part_len);
        p += part_len;
        if (i + 1 < argc) *p++ = ' ';
    }
    *p = '\0';
    return text;
}

static int show_and_wait(const char *path) {
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }

    if (pid == 0) {
        execlp("show", "show", path, (char *)NULL);
        perror("show");
        _exit(errno == ENOENT ? 127 : 126);
    }

    child_pid = pid;

    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        perror("waitpid");
        child_pid = -1;
        return 1;
    }

    child_pid = -1;

    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: qr \"text\"\n");
        return 2;
    }

    atexit(cleanup_temp);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    char *text = join_args(argc, argv);
    if (text == NULL) {
        fprintf(stderr, "qr: out of memory\n");
        return 1;
    }

    uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
    uint8_t temp[qrcodegen_BUFFER_LEN_MAX];
    bool ok = qrcodegen_encodeText(text, temp, qrcode,
            qrcodegen_Ecc_MEDIUM,
            qrcodegen_VERSION_MIN,
            qrcodegen_VERSION_MAX,
            qrcodegen_Mask_AUTO,
            true);
    free(text);

    if (!ok) {
        fprintf(stderr, "qr: input is too long for a QR code\n");
        return 1;
    }

    char template[] = "/tmp/qr-XXXXXX.bmp";
    int fd = mkstemps(template, 4);
    if (fd < 0) {
        perror("mkstemps");
        return 1;
    }
    close(fd);

    if (strlen(template) >= sizeof(temp_path)) {
        fprintf(stderr, "qr: temporary path is too long\n");
        unlink(template);
        return 1;
    }
    strcpy(temp_path, template);

    if (!write_qr_bmp(temp_path, qrcode)) {
        cleanup_temp();
        return 1;
    }

    int rc = show_and_wait(temp_path);
    cleanup_temp();
    return rc;
}
