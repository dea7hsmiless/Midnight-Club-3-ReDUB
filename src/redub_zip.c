/*
 * redub_zip.c -- a STORE-only zip writer for the diagnostics bundle.
 *
 * See redub_zip.h for why this exists: Linux and iOS ship no zip tool and
 * no zlib, so the archive is written directly. STORE (method 0) needs only
 * a CRC-32, which is thirty lines, and every unpacker reads it.
 *
 * The streaming context is a single file-scope object: the only caller is
 * the --diagnostics command, which runs alone before any game code.
 */
#include "redub_zip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* One central-directory record, kept until the archive is closed. */
typedef struct {
    char     name[256];
    unsigned crc;
    unsigned size;
    unsigned offset;
} Entry;

static FILE   *s_file;
static char    s_path[1024];
static Entry  *s_entries;
static int     s_count;
static int     s_cap;
static unsigned s_offset;      /* bytes in s_file so far */
static int     s_failed;

/* CRC-32 as used by zip (polynomial 0xEDB88320, reflected). Built on first
 * use; the table costs 1 KiB and the bundle is a few hundred kilobytes. */
static unsigned s_crc_table[256];
static int s_crc_ready;

static void crc_build(void)
{
    unsigned i, j, c;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++)
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        s_crc_table[i] = c;
    }
    s_crc_ready = 1;
}

static unsigned crc_of(const void *data, size_t n)
{
    const unsigned char *p = (const unsigned char *)data;
    unsigned c = 0xFFFFFFFFu;
    size_t i;
    if (!s_crc_ready) crc_build();
    for (i = 0; i < n; i++)
        c = s_crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static void put16(unsigned v)
{
    unsigned char b[2];
    b[0] = (unsigned char)(v & 0xFF);
    b[1] = (unsigned char)((v >> 8) & 0xFF);
    if (fwrite(b, 1, 2, s_file) != 2) s_failed = 1;
    s_offset += 2;
}

static void put32(unsigned long v)
{
    unsigned char b[4];
    b[0] = (unsigned char)(v & 0xFF);
    b[1] = (unsigned char)((v >> 8) & 0xFF);
    b[2] = (unsigned char)((v >> 16) & 0xFF);
    b[3] = (unsigned char)((v >> 24) & 0xFF);
    if (fwrite(b, 1, 4, s_file) != 4) s_failed = 1;
    s_offset += 4;
}

/* Date and time in the DOS format a zip header carries. Done in integer
 * arithmetic rather than localtime so the result is the same in every C
 * library: UTC, days since the epoch converted by the civil-from-days
 * algorithm. */
static void dos_time_date(unsigned *dtime, unsigned *ddate)
{
    long long days = (long long)(time(NULL) / 86400);
    long long z = days + 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned long long doe = (unsigned long long)(z - era * 146097);
    unsigned long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = (long long)yoe + era * 400;
    unsigned long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned long long mp = (5 * doy + 2) / 153;
    unsigned d = (unsigned)(doy - (153 * mp + 2) / 5 + 1);
    unsigned m = (unsigned)(mp < 10 ? mp + 3 : mp - 9);
    unsigned year = (unsigned)(y + (m <= 2));
    time_t secs = time(NULL) % 86400;

    if (year < 1980) year = 1980;
    *dtime = ((unsigned)(secs / 3600) << 11) |
             ((unsigned)((secs / 60) % 60) << 5) |
             (unsigned)(secs % 60);
    *ddate = ((year - 1980) << 9) | (m << 5) | d;
}

int redub_zip_begin(const char *zip_path)
{
    s_file = fopen(zip_path, "wb");
    if (!s_file) return -1;
    snprintf(s_path, sizeof s_path, "%s", zip_path);
    s_offset = 0;
    s_count = 0;
    s_cap = 0;
    s_failed = 0;
    s_entries = NULL;
    return 0;
}

int redub_zip_add(const char *name, const void *data, size_t size)
{
    Entry *e;
    unsigned dtime, ddate, crc;

    if (!s_file || s_failed) return -1;
    if (s_count == s_cap) {
        int cap = s_cap ? s_cap * 2 : 8;
        Entry *grown = (Entry *)realloc(s_entries, (size_t)cap * sizeof *grown);
        if (!grown) { s_failed = 1; return -1; }
        s_entries = grown;
        s_cap = cap;
    }
    e = &s_entries[s_count];
    snprintf(e->name, sizeof e->name, "%s", name);
    e->crc = crc_of(data, size);
    e->size = (unsigned)size;
    e->offset = s_offset;
    dos_time_date(&dtime, &ddate);

    crc = e->crc;
    put32(0x04034B50ul);            /* local file header */
    put16(20);                      /* version needed */
    put16(0x0800);                  /* UTF-8 names */
    put16(0);                       /* method: stored */
    put16(dtime);
    put16(ddate);
    put32(crc);
    put32(e->size);                 /* compressed size */
    put32(e->size);                 /* uncompressed size */
    put16((unsigned)strlen(e->name));
    put16(0);                       /* extra length */
    if (fwrite(e->name, 1, strlen(e->name), s_file) != strlen(e->name)) s_failed = 1;
    s_offset += (unsigned)strlen(e->name);
    if (size && fwrite(data, 1, size, s_file) != size) s_failed = 1;
    s_offset += e->size;

    s_count++;
    return s_failed ? -1 : 0;
}

int redub_zip_finish(void)
{
    unsigned cd_start = s_offset, cd_size = 0, dtime, ddate;
    int i;

    if (!s_file) return -1;
    dos_time_date(&dtime, &ddate);
    for (i = 0; i < s_count; i++) {
        const Entry *e = &s_entries[i];
        size_t n = strlen(e->name);
        put32(0x02014B50ul);        /* central directory header */
        put16(20);                  /* version made by */
        put16(20);                  /* version needed */
        put16(0x0800);
        put16(0);
        put16(dtime);
        put16(ddate);
        put32(e->crc);
        put32(e->size);
        put32(e->size);
        put16((unsigned)n);
        put16(0);                   /* extra */
        put16(0);                   /* comment */
        put16(0);                   /* disk number */
        put16(0);                   /* internal attributes */
        put32(0);                   /* external attributes */
        put32(e->offset);
        if (fwrite(e->name, 1, n, s_file) != n) s_failed = 1;
        s_offset += (unsigned)n;
    }
    cd_size = s_offset - cd_start;

    put32(0x06054B50ul);            /* end of central directory */
    put16(0);
    put16(0);
    put16((unsigned)s_count);
    put16((unsigned)s_count);
    put32(cd_size);
    put32(cd_start);
    put16(0);

    if (fclose(s_file) != 0) s_failed = 1;
    s_file = NULL;
    free(s_entries);
    s_entries = NULL;

    if (s_failed) {
        remove(s_path);
        return -1;
    }
    return 0;
}

void redub_zip_abort(void)
{
    if (s_file) {
        fclose(s_file);
        s_file = NULL;
    }
    free(s_entries);
    s_entries = NULL;
    if (s_path[0]) remove(s_path);
    s_path[0] = 0;
    s_failed = 0;
    s_count = s_cap = 0;
    s_offset = 0;
}

int redub_zip_write(const char *zip_path, const char *const *files, int count)
{
    int i, result = -1;

    if (redub_zip_begin(zip_path) != 0) return -1;
    for (i = 0; i < count; i++) {
        FILE *f;
        long size;
        void *data;
        const char *base = files[i], *slash = strrchr(files[i], '/');

        if (slash && slash[1]) base = slash + 1;
        slash = strrchr(base, '\\');
        if (slash && slash[1]) base = slash + 1;

        f = fopen(files[i], "rb");
        if (!f) continue;               /* a missing file is simply not in the bundle */
        if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0) { fclose(f); continue; }
        rewind(f);
        data = malloc((size_t)size + 1);
        if (!data) { fclose(f); continue; }
        if (size && fread(data, 1, (size_t)size, f) != (size_t)size) {
            free(data);
            fclose(f);
            continue;
        }
        fclose(f);
        if (redub_zip_add(base, data, (size_t)size) != 0) { free(data); goto out; }
        free(data);
    }
    result = redub_zip_finish();
out:
    if (result != 0) redub_zip_abort();
    return result;
}

/* Append the last cap bytes of a file, under base_name in the archive.
 * Logs on a long session reach hundreds of megabytes and a report needs
 * the end, so the cap is a size, not a line count. */
int redub_zip_add_tail(const char *path, const char *base_name, long cap)
{
    FILE *f;
    long size;
    void *data;
    size_t want;
    int result;

    f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0) { fclose(f); return -1; }
    if (cap > 0 && size > cap) {
        if (fseek(f, size - cap, SEEK_SET) != 0) { fclose(f); return -1; }
        size = cap;
    } else {
        rewind(f);
    }
    data = malloc((size_t)size + 1);
    if (!data) { fclose(f); return -1; }
    want = (size_t)size;
    if (want && fread(data, 1, want, f) != want) {
        free(data);
        fclose(f);
        return -1;
    }
    fclose(f);
    result = redub_zip_add(base_name, data, want);
    free(data);
    return result;
}
