/*
 * redub_zip.h -- a zip writer small enough to live in the game.
 *
 * The diagnostics bundle is the same idea on every platform, but the tools
 * that make a zip are not: Windows has ZipArchive, Android has
 * java.util.zip, and Linux and iOS have neither (the AppImage bundles no
 * zip, no libz and no bsdtar, and `zip` is not installed on a default
 * Ubuntu). This writes a plain STORE archive -- no deflate, so no zlib --
 * which every unpacker reads.
 *
 * Only what a report needs: a handful of small text files, each stored
 * under its basename.
 */
#ifndef REDUB_ZIP_H
#define REDUB_ZIP_H

#include <stddef.h>

/* Write one archive at zip_path holding each file in files[0..count-1],
 * stored under its basename. Returns 0 on success, -1 on failure (a file
 * that cannot be read, or an archive that cannot be written). Partial
 * archives are removed rather than left behind. */
int redub_zip_write(const char *zip_path, const char *const *files, int count);

/* Add one in-memory entry. Call redub_zip_begin, then this per entry, then
 * redub_zip_finish. Used where the text is generated rather than read from
 * disk. Returns 0 on success. */
int redub_zip_begin(const char *zip_path);
int redub_zip_add(const char *name, const void *data, size_t size);
int redub_zip_finish(void);
void redub_zip_abort(void);

/* Append the last cap bytes of path, stored as base_name. cap <= 0 stores
 * the whole file. Returns 0 on success. */
int redub_zip_add_tail(const char *path, const char *base_name, long cap);

#endif /* REDUB_ZIP_H */
