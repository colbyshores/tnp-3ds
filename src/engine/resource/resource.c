/*
 * resource.c — the engine's RES subsystem (see resource.h for the contract and
 * the citations).
 *
 * Layout of one mount:
 *
 *   PAL_FS_Open(path) -> fd, filesize
 *   [0,48)            packheader_t          read once at mount
 *   [packDirPos,+)    64-byte index records read once at mount
 *
 * The two regions are not adjacent in the file, so they are copied into one
 * PAL-allocated image laid out as [header][index] — the layout libasset's
 * vpk_parse_index() parses. The archive view then points into that image, so a
 * mounted pack costs its index in RAM and nothing else; payload bytes are read
 * from disk per entry, exactly as RES_LoadResource 0x46fa80 did with the pack
 * descriptor's file handle (resource-layer.md §4.5).
 *
 * The mount table is an array of at most RES_MAX_PACKS of those mounts, filled
 * in the order the caller supplies them (Resource_Init puts one in slot 0,
 * Resource_Mount appends). A lookup walks that array front to back and the first
 * pack holding the name answers — see the precedence note in resource.h for how
 * that differs from the retail layer's last-mount-wins (§4.3) and why the two
 * are indistinguishable on the shipped archives.
 *
 * Every byte of I/O goes through PAL_FS_* and every buffer through PAL_Mem_*.
 * The container and codec calls go to libasset (src/asset), which is portable
 * pure computation and holds no platform handle of its own.
 *
 * Provenance: spec-derived (GPL v2 posture), see resource.h.
 */
#include "resource.h"

#include "vpk.h"
#include "pal.h"

#define RES_PATH_CAP 512

typedef struct {
    int            mounted;
    pal_file       fd;        /* kept open for the mount, as the original does */
    size_t         filesize;
    uint8_t       *image;     /* [header][index], PAL_Mem-owned                */
    vpk_archive_t  archive;   /* view into image                               */
    char           path[RES_PATH_CAP];
} resource_pack_t;

/*
 * The mount table. Static, bounded, and ordered: index 0 is the first pack the
 * caller supplied, and res_mount_count is how many slots are live. Nothing here
 * is dynamic — the ceiling is RES_MAX_PACKS and exceeding it is reported, not
 * absorbed.
 */
static resource_pack_t res_packs[RES_MAX_PACKS];
static int res_mount_count;

/* --- tiny string helpers ----------------------------------------------------
 * Hand-rolled for the same reason engine_frame.c hand-rolls its stat line: the
 * engine objects must not reference libc, so `make boundary` sees PAL_* and the
 * shared codec and nothing else. All are bounded and NUL-terminate. */

static void res_copy_str(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (cap == 0) return;
    if (src == NULL) { dst[0] = '\0'; return; }
    while (i + 1 < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void res_append(char *dst, size_t cap, size_t *pos, const char *src)
{
    size_t i = 0;
    if (src == NULL) return;
    while (src[i] != '\0' && *pos + 1 < cap) dst[(*pos)++] = src[i++];
    dst[*pos] = '\0';
}

static void res_append_ulong(char *dst, size_t cap, size_t *pos, unsigned long v)
{
    char tmp[24];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v > 0) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0 && *pos + 1 < cap) dst[(*pos)++] = tmp[--n];
    dst[*pos] = '\0';
}

static void res_copy_bytes(uint8_t *dst, const uint8_t *src, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) dst[i] = src[i];
}

static void res_log(const char *msg, const char *detail)
{
    char line[256];
    size_t p = 0;
    res_append(line, sizeof(line), &p, "RES: ");
    res_append(line, sizeof(line), &p, msg);
    if (detail != NULL) {
        res_append(line, sizeof(line), &p, ": ");
        res_append(line, sizeof(line), &p, detail);
    }
    PAL_Log(line);
}

static void res_log_mount_ok(const resource_pack_t *pack)
{
    char line[RES_PATH_CAP + 64];
    size_t p = 0;
    res_append(line, sizeof(line), &p, "RES: mounted ");
    res_append(line, sizeof(line), &p, pack->path);
    res_append(line, sizeof(line), &p, " (");
    res_append_ulong(line, sizeof(line), &p, (unsigned long)pack->archive.count);
    res_append(line, sizeof(line), &p, " entries, ");
    res_append_ulong(line, sizeof(line), &p, (unsigned long)pack->filesize);
    res_append(line, sizeof(line), &p, " bytes)");
    PAL_Log(line);
}

/* --- PAL read helpers -------------------------------------------------------
 * PAL_FS_Read is a single platform read and may return short, so every read here
 * loops. A short read that cannot be completed is reported, never papered over:
 * the original's DISK_* short-read handling was inconsistent (fatal in
 * DISK_Load, silent in DISK_AllocLoad — resource-layer.md §4.6). */

static int read_all(pal_file f, void *dst, size_t count)
{
    uint8_t *p = (uint8_t *)dst;
    size_t done = 0;
    while (done < count) {
        size_t got = PAL_FS_Read(f, p + done, count - done);
        if (got == 0) return 0;
        done += got;
    }
    return 1;
}

static void pack_reset(resource_pack_t *pack)
{
    pack->mounted = 0;
    pack->fd = PAL_FILE_NONE;
    pack->filesize = 0;
    pack->image = NULL;
    pack->archive.index = NULL;
    pack->archive.count = 0;
    pack->archive.warn_oneahex = 0;
    pack->archive.warn_version = 0;
    pack->path[0] = '\0';
}

/* Release one mount's resources and put the slot back in its empty state. Safe
 * on an empty slot, which is what makes Resource_Shutdown idempotent. */
static void pack_release(resource_pack_t *pack)
{
    if (pack->fd != PAL_FILE_NONE) {
        PAL_FS_Close(pack->fd);
    }
    if (pack->image != NULL) {
        PAL_Mem_Free(pack->image);
    }
    pack_reset(pack);
}

/*
 * Mount one pack into `pack`, which the caller has already reset or allocated.
 *
 * This is the whole per-pack validation and it is unchanged from the single-pack
 * version of this file: open, 48-byte header, marker, the index-vs-file-size
 * check, index read, index parse. On any failure the slot is left empty and
 * nothing the caller already mounted is touched.
 */
static resource_result pack_mount(resource_pack_t *pack, const char *vpk_path)
{
    pal_file fd = PAL_FILE_NONE;
    size_t size = 0;
    size_t imglen;
    uint8_t raw[VPK_HEADER_SIZE];
    uint8_t *image = NULL;
    vpk_header_t hdr;
    int st;

    pack_reset(pack);

    if (vpk_path == NULL || vpk_path[0] == '\0') {
        res_log("no pack path supplied", NULL);
        return RESOURCE_ERR_FORMAT;
    }
    if (PAL_FS_Open(vpk_path, &fd, &size) != PAL_OK) {
        res_log("cannot open pack", vpk_path);
        return RESOURCE_ERR_IO;
    }
    if (size < VPK_HEADER_SIZE || !read_all(fd, raw, sizeof(raw))) {
        res_log("pack is smaller than its 48-byte header", vpk_path);
        PAL_FS_Close(fd);
        return RESOURCE_ERR_IO;
    }

    st = vpk_parse_header(raw, sizeof(raw), &hdr);
    if (st != VPK_OK) {
        res_log(vpk_status_text(st), vpk_path);
        PAL_FS_Close(fd);
        return RESOURCE_ERR_FORMAT;
    }

    /* Stricter than the retail reader on purpose: RES_MountPack never validated
     * packDirPos + packDirLen against the file size, so a pack truncated
     * mid-write produced garbage entries with no diagnostic
     * (resource-layer.md §7 item (c)). */
    if ((size_t)hdr.packDirPos + (size_t)hdr.packDirLen != size) {
        res_log("index does not match the file size", vpk_path);
        PAL_FS_Close(fd);
        return RESOURCE_ERR_FORMAT;
    }

    imglen = (size_t)VPK_HEADER_SIZE + (size_t)hdr.packDirLen;
    image = (uint8_t *)PAL_Mem_Alloc(imglen);
    if (image == NULL) {
        res_log("out of memory for the pack index", vpk_path);
        PAL_FS_Close(fd);
        return RESOURCE_ERR_MEMORY;
    }
    res_copy_bytes(image, raw, (size_t)VPK_HEADER_SIZE);
    if (PAL_FS_Seek(fd, (long)hdr.packDirPos) != PAL_OK ||
        !read_all(fd, image + VPK_HEADER_SIZE, (size_t)hdr.packDirLen)) {
        res_log("short read of the pack index", vpk_path);
        PAL_Mem_Free(image);
        PAL_FS_Close(fd);
        return RESOURCE_ERR_IO;
    }

    st = vpk_parse_index(image, imglen, &pack->archive);
    if (st != VPK_OK) {
        res_log(vpk_status_text(st), vpk_path);
        PAL_Mem_Free(image);
        PAL_FS_Close(fd);
        return RESOURCE_ERR_FORMAT;
    }

    pack->mounted = 1;
    pack->fd = fd;
    pack->filesize = size;
    pack->image = image;
    res_copy_str(pack->path, sizeof(pack->path), vpk_path);

    /* Advisory only — the game never checked versionMajor (resource-layer.md §7). */
    if (pack->archive.warn_version) res_log("warning: pack versionMajor is not 1", NULL);
    if (pack->archive.warn_oneahex) res_log("warning: pack byte 34 is not 0x1A", NULL);
    res_log_mount_ok(pack);
    return RESOURCE_OK;
}

/* --- public ---------------------------------------------------------------- */

resource_result Resource_Init(const char *vpk_path)
{
    resource_result rr;

    Resource_Shutdown();
    rr = pack_mount(&res_packs[0], vpk_path);
    if (rr != RESOURCE_OK) {
        res_mount_count = 0;
        return rr;
    }
    res_mount_count = 1;
    return RESOURCE_OK;
}

resource_result Resource_Mount(const char *vpk_path)
{
    resource_result rr;

    if (res_mount_count >= RES_MAX_PACKS) {
        char why[RES_PATH_CAP + 64];
        size_t w = 0;
        res_append(why, sizeof(why), &w, vpk_path != NULL ? vpk_path : "(no path)");
        res_append(why, sizeof(why), &w, ": pack table is full at ");
        res_append_ulong(why, sizeof(why), &w, (unsigned long)RES_MAX_PACKS);
        res_log("cannot mount", why);
        return RESOURCE_ERR_FULL;
    }

    rr = pack_mount(&res_packs[res_mount_count], vpk_path);
    if (rr != RESOURCE_OK) return rr; /* slot was reset by pack_mount: nothing leaks */
    res_mount_count++;
    return RESOURCE_OK;
}

void Resource_Shutdown(void)
{
    int i;
    for (i = 0; i < RES_MAX_PACKS; i++) {
        pack_release(&res_packs[i]);
    }
    res_mount_count = 0;
}

/*
 * Find `name` in the mounted set. Mount order is search order and the first pack
 * that holds the name answers; `index` receives that pack's slot on success.
 */
static int pack_find(const char *name, vpk_entry_t *e, int *index)
{
    int i;
    for (i = 0; i < res_mount_count; i++) {
        if (vpk_archive_find(&res_packs[i].archive, name, e) == VPK_OK) {
            if (index != NULL) *index = i;
            return 1;
        }
    }
    return 0;
}

resource_result Resource_LoadFile(const char *name, void **out, size_t *len)
{
    vpk_entry_t e;
    resource_pack_t *pack;
    uint8_t *data = NULL;
    uint8_t *staged = NULL;
    size_t storedlen;
    long ulen;
    int slot = -1;

    if (out != NULL) *out = NULL;
    if (len != NULL) *len = 0;
    if (res_mount_count == 0) return RESOURCE_ERR_NOTMOUNTED;
    if (name == NULL || out == NULL) return RESOURCE_ERR_FORMAT;

    if (!pack_find(name, &e, &slot) || slot < 0) {
        return RESOURCE_ERR_NOTFOUND;
    }
    pack = &res_packs[slot];

    /* The index was range-checked at mount; re-check the arithmetic here so a
     * corrupt entry can never turn into an out-of-bounds file read. */
    if (e.filepos < 0 || e.filelen < 0 ||
        (size_t)e.filepos + (size_t)e.filelen > pack->filesize) {
        res_log("entry range is outside the pack", e.name);
        return RESOURCE_ERR_FORMAT;
    }
    storedlen = (size_t)e.filelen;

    if (PAL_FS_Seek(pack->fd, (long)e.filepos) != PAL_OK) {
        res_log("seek failed", e.name);
        return RESOURCE_ERR_IO;
    }

    if (e.compresstype == 0) {
        /* Stored: read straight into the caller's buffer — no staging copy,
         * which is also what the original's raw path did (§4.5 else-branch).
         * +1 byte so text payloads can be used as C strings. */
        data = (uint8_t *)PAL_Mem_Alloc(storedlen + 1);
        if (data == NULL) return RESOURCE_ERR_MEMORY;
        if (storedlen > 0 && !read_all(pack->fd, data, storedlen)) {
            res_log("short read", e.name);
            PAL_Mem_Free(data);
            return RESOURCE_ERR_IO;
        }
        data[storedlen] = '\0';
        *out = data;
        if (len != NULL) *len = storedlen;
        return RESOURCE_OK;
    }

    /* Compressed. Two-pass contract (resource-layer.md §4.5, §8.6): the stored
     * size dword is read first, the destination is allocated at that exact
     * size, then the stream is decoded into it. The staging buffer holds the
     * compressed bytes only — the original used CRT malloc for it and leaked it
     * on the fatal paths (§4.5 note); here it is PAL memory and always freed. */
    if (storedlen == 0) {
        res_log("compressed entry declares zero stored bytes", e.name);
        return RESOURCE_ERR_FORMAT;
    }
    staged = (uint8_t *)PAL_Mem_Alloc(storedlen);
    if (staged == NULL) return RESOURCE_ERR_MEMORY;
    if (!read_all(pack->fd, staged, storedlen)) {
        res_log("short read of compressed data", e.name);
        PAL_Mem_Free(staged);
        return RESOURCE_ERR_IO;
    }

    ulen = vpk_rle_decompressed_size(staged, storedlen);
    if (ulen <= 0) {
        if (ulen == 0) res_log("compressed entry declares zero bytes", e.name);
        else res_log(vpk_status_text((int)ulen), e.name);
        PAL_Mem_Free(staged);
        return RESOURCE_ERR_FORMAT;
    }
    data = (uint8_t *)PAL_Mem_Alloc((size_t)ulen + 1);
    if (data == NULL) {
        PAL_Mem_Free(staged);
        return RESOURCE_ERR_MEMORY;
    }
    if (vpk_decode_entry(staged, storedlen, &e, data, (size_t)ulen) != ulen) {
        res_log("decompress failed", e.name);
        PAL_Mem_Free(staged);
        PAL_Mem_Free(data);
        return RESOURCE_ERR_FORMAT;
    }
    PAL_Mem_Free(staged);
    data[ulen] = '\0';

    *out = data;
    if (len != NULL) *len = (size_t)ulen;
    return RESOURCE_OK;
}

int Resource_Exists(const char *name)
{
    if (res_mount_count == 0 || name == NULL) return 0;
    return pack_find(name, NULL, NULL) ? 1 : 0;
}

void Resource_Free(void *buf)
{
    PAL_Mem_Free(buf);
}

const char *Resource_MountPath(void)
{
    return res_packs[0].path;
}

const char *Resource_MountPathAt(int index)
{
    static const char empty[1] = { '\0' };
    if (index < 0 || index >= res_mount_count) return empty;
    return res_packs[index].path;
}

int Resource_MountCount(void)
{
    return res_mount_count;
}

uint32_t Resource_EntryCount(void)
{
    uint32_t total = 0;
    int i;
    for (i = 0; i < res_mount_count; i++) total += res_packs[i].archive.count;
    return total;
}

uint32_t Resource_PackEntryCount(int index)
{
    if (index < 0 || index >= res_mount_count) return 0;
    return res_packs[index].archive.count;
}

int Resource_WarnVersion(void)
{
    int i;
    for (i = 0; i < res_mount_count; i++)
        if (res_packs[i].archive.warn_version) return 1;
    return 0;
}

const char *Resource_StatusText(resource_result r)
{
    switch (r) {
    case RESOURCE_OK:               return "ok";
    case RESOURCE_ERR_NOTMOUNTED:   return "no pack is mounted";
    case RESOURCE_ERR_NOTFOUND:     return "name not in any mounted pack";
    case RESOURCE_ERR_IO:           return "file I/O failed";
    case RESOURCE_ERR_FORMAT:       return "pack or blob is malformed";
    case RESOURCE_ERR_MEMORY:       return "out of memory";
    case RESOURCE_ERR_FULL:         return "the pack table is full";
    default:                        return "unknown error";
    }
}
