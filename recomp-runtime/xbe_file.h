/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DOA2U_RECOMP_XBE_FILE_H
#define DOA2U_RECOMP_XBE_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static inline uint32_t xbe_le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* An XBE's sections, so the tables in its data section can be read through
   their virtual addresses: the game names its music and its costume files there. */
typedef struct Xbe {
    FILE *file;
    uint32_t base;
    struct { uint32_t at, size, file_at; } sections[32];
    unsigned count;
} Xbe;

static inline bool xbe_open(Xbe *xbe, const char *path)
{
    memset(xbe, 0, sizeof *xbe);
    uint8_t magic[4], head[8], directory[8];
    xbe->file = fopen(path, "rb");
    if (xbe->file == NULL) return false;
    bool ok = fseek(xbe->file, 0, SEEK_SET) == 0 && fread(magic, 1u, sizeof magic, xbe->file) == sizeof magic &&
        memcmp(magic, "XBEH", 4u) == 0 &&
        fseek(xbe->file, 0x100, SEEK_SET) == 0 && fread(head, 1u, sizeof head, xbe->file) == sizeof head;
    if (ok) xbe->base = xbe_le32(head + 4);
    ok = ok && fseek(xbe->file, 0x11cu, SEEK_SET) == 0 && fread(directory, 1u, 8u, xbe->file) == 8u;
    const uint32_t count = ok ? xbe_le32(directory) : 0u, at = ok ? xbe_le32(directory + 4) : 0u;
    /* Each section: flags, virtual address, virtual size, file address, file size. */
    ok = ok && at >= xbe->base && count > 0u && count <= sizeof xbe->sections / sizeof xbe->sections[0] &&
        fseek(xbe->file, (long)(at - xbe->base), SEEK_SET) == 0;
    for (uint32_t i = 0u; ok && i < count; ++i) {
        uint8_t section[20];
        ok = fread(section, 1u, sizeof section, xbe->file) == sizeof section &&
            fseek(xbe->file, 56L - (long)sizeof section, SEEK_CUR) == 0;
        if (!ok) break;
        xbe->sections[i].at = xbe_le32(section + 4);
        xbe->sections[i].size = xbe_le32(section + 16);
        xbe->sections[i].file_at = xbe_le32(section + 12);
        ++xbe->count;
    }
    if (!ok) { fclose(xbe->file); xbe->file = NULL; }
    return ok;
}

static inline void xbe_close(Xbe *xbe)
{
    if (xbe->file != NULL) fclose(xbe->file);
    xbe->file = NULL;
}

static inline bool xbe_at(const Xbe *xbe, uint32_t va, size_t size, long *at)
{
    for (unsigned i = 0u; i < xbe->count; ++i) {
        const uint32_t start = xbe->sections[i].at;
        if (va < start || (uint64_t)(va - start) + size > xbe->sections[i].size) continue;
        *at = (long)(xbe->sections[i].file_at + (va - start));
        return true;
    }
    return false;
}

static inline bool xbe_read(Xbe *xbe, uint32_t va, void *out, size_t size)
{
    long at;
    return xbe_at(xbe, va, size, &at) && fseek(xbe->file, at, SEEK_SET) == 0 &&
        fread(out, 1u, size, xbe->file) == size;
}

#endif
