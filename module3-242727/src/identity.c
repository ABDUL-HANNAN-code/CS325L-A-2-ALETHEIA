/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "identity.h"
#include "common.h"
#include "protocol.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

static void clean_into(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (!cap)
        return;
    for (const char *p = src ? src : ""; *p && i + 1 < cap; p++) {
        char c = *p;
        if (c == '|' || c == '\n' || c == '\r' || c == ';')
            c = ',';
        if ((unsigned char)c < 0x20)
            c = ' ';
        dst[i++] = c;
    }
    dst[i] = '\0';
    char *t = trim(dst);
    if (t != dst)
        memmove(dst, t, strlen(t) + 1);
}

static int sysfs_str(const char *path, char *out, size_t cap)
{
    if (cap == 0)
        return -1;
    out[0] = '\0';
    if (read_file(path, out, cap) < 0)
        return -1;
    char *nl = strpbrk(out, "\r\n");
    if (nl)
        *nl = '\0';
    return 0;
}

/* Serial number of a whole disk. NVMe has device/serial and virtio has serial.
 * SCSI, SATA and USB disks have neither: theirs is in the binary SCSI page
 * 0x80 (byte 1 = page code, bytes 2-3 = length, then the text). */
static void disk_serial(const char *disk, char *out, size_t cap)
{
    static const char *const text[] = { "device/serial", "serial" };
    char path[PATH_MAX];
    out[0] = '\0';
    for (size_t i = 0; i < sizeof(text) / sizeof(text[0]); i++) {
        snprintf(path, sizeof(path), "/sys/block/%s/%s", disk, text[i]);
        if (sysfs_str(path, out, cap) == 0 && out[0])
            return;
    }
    snprintf(path, sizeof(path), "/sys/block/%s/device/vpd_pg80", disk);
    out[0] = '\0';
    unsigned char page[256];
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    size_t n = fread(page, 1, sizeof(page), f);
    fclose(f);
    if (n < 4 || page[1] != 0x80)
        return;
    size_t len = ((size_t)page[2] << 8) | page[3];
    if (len > n - 4)
        len = n - 4;
    if (len >= cap)
        len = cap - 1;
    memcpy(out, page + 4, len);
    out[len] = '\0';
}

void identity_disk_name(const char *source, char *out, size_t cap)
{
    const char *base = strrchr(source, '/');
    base = base ? base + 1 : source;
    snprintf(out, cap, "%s", base);
    char part[PATH_MAX], resolved[PATH_MAX];
    snprintf(part, sizeof(part), "/sys/class/block/%s/partition", base);
    if (access(part, R_OK) == 0) {
        snprintf(part, sizeof(part), "/sys/class/block/%s/..", base);
        if (realpath(part, resolved)) {
            const char *parent = strrchr(resolved, '/');
            if (parent && parent[1])
                snprintf(out, cap, "%s", parent + 1);
        }
    }
}

const char *protection_state(const char *source, char *buf, size_t cap)
{
    if (!is_block_device(source)) {
        snprintf(buf, cap, "regular-file");
        return buf;
    }
    char disk[128], path[PATH_MAX], val[32];
    identity_disk_name(source, disk, sizeof(disk));
    snprintf(path, sizeof(path), "/sys/block/%s/%s", disk, ALETHEIA_PROTECT_ATTR);
    if (sysfs_str(path, val, sizeof(val)) != 0) {
        snprintf(buf, cap, "unsupported");
        return buf;
    }
    if (strcmp(val, "1") == 0)
        snprintf(buf, cap, "protected");
    else if (strcmp(val, "0") == 0)
        snprintf(buf, cap, "unprotected");
    else
        snprintf(buf, cap, "unknown");
    return buf;
}

int protection_required(const char *source, char *state, size_t cap)
{
    if (!is_block_device(source)) {
        snprintf(state, cap, "regular-file");
        return 0;
    }
    protection_state(source, state, cap);
    return strcmp(state, "protected") != 0;
}

int identity_capture(const char *source, char *out, size_t cap)
{
    struct stat st;
    if (stat(source, &st) != 0)
        return -1;
    char real[PATH_MAX];
    if (!realpath(source, real))
        snprintf(real, sizeof(real), "%s", source);

    if (S_ISBLK(st.st_mode)) {
        uint64_t bytes = 0;
        if (file_size(source, &bytes) != 0)
            bytes = 0;
        char disk[128], size_path[PATH_MAX], val[64];
        identity_disk_name(source, disk, sizeof(disk));
        snprintf(size_path, sizeof(size_path), "/sys/block/%s/size", disk);
        uint64_t sectors = 0;
        if (sysfs_str(size_path, val, sizeof(val)) == 0)
            sectors = strtoull(val, NULL, 10);
        if (bytes == 0 && sectors > 0)
            bytes = sectors * 512ULL;

        char vendor[128] = "", model[128] = "", serial[128] = "";
        snprintf(size_path, sizeof(size_path), "/sys/block/%s/device/vendor", disk);
        if (sysfs_str(size_path, vendor, sizeof(vendor)) != 0) vendor[0] = '\0';
        snprintf(size_path, sizeof(size_path), "/sys/block/%s/device/model", disk);
        if (sysfs_str(size_path, model, sizeof(model)) != 0) model[0] = '\0';
        disk_serial(disk, serial, sizeof(serial));
        char ro[16] = "0";
        snprintf(size_path, sizeof(size_path), "/sys/block/%s/ro", disk);
        if (sysfs_str(size_path, ro, sizeof(ro)) != 0) snprintf(ro, sizeof(ro), "0");
        char cv[128], cm[128], cs[128];
        clean_into(cv, sizeof(cv), vendor);
        clean_into(cm, sizeof(cm), model);
        clean_into(cs, sizeof(cs), serial);
        snprintf(out, cap, "block;%s;size=%llu;disk=%s;vendor=%s;model=%s;serial=%s;ro=%s",
                 real, (unsigned long long)bytes, disk, cv, cm, cs, ro);
        return 0;
    }

    if (S_ISREG(st.st_mode)) {
        char mt[32];
        time_t t = st.st_mtime;
        struct tm tm;
        gmtime_r(&t, &tm);
        strftime(mt, sizeof(mt), "%Y-%m-%dT%H:%M:%SZ", &tm);
        snprintf(out, cap,
                 "file;%s;size=%llu;inode=%llu;mtime=%s;dev=%u:%u;mode=%04o",
                 real, (unsigned long long)st.st_size,
                 (unsigned long long)st.st_ino, mt,
                 major(st.st_dev), minor(st.st_dev), st.st_mode & 0777);
        return 0;
    }

    snprintf(out, cap, "other;%s;dev=%u:%u;mode=%04o", real,
             major(st.st_dev), minor(st.st_dev), st.st_mode & 0777);
    return 0;
}
