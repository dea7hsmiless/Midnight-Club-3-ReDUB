/*
 * redub-zip -- pack files into a zip, for the diagnostics bundle.
 *
 * The AppImage carries no zip tool and no zlib, and `zip` is not installed
 * on a default Ubuntu, so the --diagnostics command would fail on exactly
 * the machines that need it. This is the smallest way to have one: the
 * writer in src/redub_zip.c behind a command line.
 *
 * Usage: redub-zip OUT.zip FILE...
 *
 * Each FILE is stored under its basename. A file that cannot be read is
 * left out rather than failing the bundle.
 */
#include <stdio.h>
#include <string.h>

#include "redub_zip.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: redub-zip OUT.zip FILE...\n");
        return 2;
    }
    if (argc == 2) {
        /* An empty archive is a valid answer: nothing to report yet. */
        if (redub_zip_begin(argv[1]) != 0) {
            fprintf(stderr, "redub-zip: cannot write %s\n", argv[1]);
            return 1;
        }
        if (redub_zip_finish() != 0) {
            fprintf(stderr, "redub-zip: cannot write %s\n", argv[1]);
            return 1;
        }
        return 0;
    }
    if (redub_zip_write(argv[1], (const char *const *)&argv[2], argc - 2) != 0) {
        fprintf(stderr, "redub-zip: cannot write %s\n", argv[1]);
        return 1;
    }
    return 0;
}
