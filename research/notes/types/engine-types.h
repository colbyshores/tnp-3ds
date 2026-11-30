/*
 * engine-types.h — Take No Prisoners / Vampire engine runtime type library
 *
 * Source of truth: research/notes/analysis/loader-validation.md (confirmed by
 * direct field-by-field reads of the retail loaders/writers in tnp.exe), plus
 * research/notes/formats/{vbm,vpk,sfd,seq,tex}.md.
 *
 * Evidence standard (PROJECT-SPEC 0.4): every struct cites the function that
 * proves it. Confidence is noted per struct. Fields whose offset is proven are
 * given explicitly; where only the total runtime size is proven, the tail is
 * padded with a `reserved` array and marked so the size is exact.
 *
 * All integers little-endian. Image base 0x400000. i386, MSVC 5.0, __cdecl.
 *
 * This header is the input to the Ghidra type-application script
 * (ApplyEngineTypes.java). Keep it parseable by Ghidra's C parser: plain
 * structs/typedefs only, no preprocessor, no attributes.
 */

/* ---- VBM map header (runtime read = 104 bytes) --------------------------
 * Proven by ParseVBMFile @ 0x493f00 (loader-validation.md 1.1). Confidence:
 * confirmed. The loader reads the whole header with one fread of 0x68 = 104
 * bytes into a contiguous buffer (FUN_004ad130(&local_710, 0x68, 1, f)) and
 * then references only the fields that have a named local. The dwords at
 * +0x08 and +0x30 fall in unread gaps - Ghidra declares no local for either,
 * because nothing in ParseVBMFile ever loads them. Lightmaps are reached via
 * each face's per-face (back-patched) lightmapFileOffset, not via a header
 * field. Nothing at or beyond +0x68 is read: 0x68 is simply the first byte
 * past the 104-byte record, so there is no collDataOffset access and none may
 * be described as a header field. majorVersion (+0x04) must be 10. */
typedef struct vbm_header_t {
    char   nameId[4];          /* +0x00  "VBM " magic */
    short  majorVersion;       /* +0x04  must == 10 */
    short  minorVersion;       /* +0x06  not validated by loader */
    int    fileSize;           /* +0x08  not read: in the unread gap between
                                        * version@+0x04 and textureCount@+0x0c;
                                        * no local is bound to it */
    int    textureCount;       /* +0x0c  alloc *32 */
    int    textureNameOffset;  /* +0x10 */
    int    kvCount;            /* +0x14  alloc *64 */
    int    kvOffset;           /* +0x18 */
    int    vertexCount;        /* +0x1c  alloc *12 */
    int    vertexOffset;       /* +0x20 */
    int    planeCount;         /* +0x24  alloc *24 */
    int    planeOffset;        /* +0x28 */
    int    faceCount;          /* +0x2c  alloc *0x88 */
    int    lightMapOffset;     /* +0x30  not read at all: no local is bound to
                                        * this offset; the 104-byte fread covers
                                        * it but nothing consumes it */
    int    faceOffset;         /* +0x34 */
    int    textureSystemCount; /* +0x38  alloc *28 */
    int    textureSystemOffset;/* +0x3c */
    int    bspCount;           /* +0x40  alloc *0x5c */
    int    bspOffset;          /* +0x44 */
    int    actorCount;         /* +0x48  carve check count*0x1c; the allocation
                                        * itself is a fixed 200000-byte
                                        * "vbm_wactors" arena (see actor_t) */
    int    actorOffset;        /* +0x4c */
    int    polyCount;          /* +0x50  alloc *0xec */
    int    polyOffset;         /* +0x54 */
    int    dimmerCount;        /* +0x58  alloc *0x30 */
    int    dimmerOffset;       /* +0x5c */
    int    dimMapCount;        /* +0x60  alloc *4 */
    int    dimMapOffset;       /* +0x64 */
} vbm_header_t;                /* 104 bytes */

/* ---- VBM runtime structs (allocation strides) ---------------------------
 * Proven by ParseVBMFile alloc sizes (loader-validation.md 1.5). The runtime
 * stores pointers where the on-disk record stored indices. Confidence:
 * confirmed for sizes; field offsets confirmed where noted. */

/* rplane_t - runtime 24 (0x18). On-disk 16 = normal[3]+dist; the runtime tail
 * is NOT file data and the plane array is never zeroed, so +0x10..+0x17 hold
 * uninitialised memory. The loader's only in-place fixup is
 * `*(byte*)(plane+0x14) = *(byte*)(plane+0x14) & 0xfe` (asm 0x494559:
 * `mov 0xc(%edi),%cl; and $0xfe,%cl` with edi = DAT_006b5dbc+8), i.e. bit 0 of
 * +0x14 is force-cleared at load. Confidence: confirmed (mask)/probable (name). */
typedef struct rplane_t {
    float  normal[3];          /* +0x00 */
    float  dist;               /* +0x0c */
    int    uninit_10;          /* +0x10  never written (uninitialised) */
    char   flag14;             /* +0x14  bit 0 cleared by the loader; rest uninit */
    char   uninit_15[3];       /* +0x15  never written */
} rplane_t;                    /* 24 bytes */

/* texture_system_t — runtime 28 (0x1c). On-disk 24 = 6 floats. */
typedef struct texture_system_t {
    float  uv[6];              /* +0x00  six floats (scale/skew/offset) */
    int    reserved;           /* +0x18  runtime tail */
} texture_system_t;            /* 28 bytes */

/* rface_t - runtime 136 (0x88), allocated zeroed:
 * MM_TagMalloc(faceCount*0x88, 5, 0, "Faces"). Field offsets confirmed field by
 * field in ParseVBMFile (loader-validation.md 1.2; types/vbm.md `VbmFace`).
 * This is also the record MungeTexture (0x4a05e0) receives in param_1.
 * On-disk record = 42 + 5*nV + 3*nV*nD. */
typedef struct rface_t {
    int    unknown_00;         /* +0x00  zeroed, never written by the loader */
    int    flags;              /* +0x04  0x08 liquid, 0x20 reverse winding,
                                        * 0x40000 no-lightmap */
    int    unknown_08[6];      /* +0x08  bbox: only 4 of 6 floats proven
                                        * (x/y bounds at +0x08/+0x0c/+0x14/+0x18);
                                        * +0x10/+0x1c UNPROVEN. Grid_InsertFace
                                        * reads it; zeroed by loader, filled by the
                                        * post-load BSP pass. (corrections-audit:
                                        * the draft's 0x496cd0/line-128245 cite is a
                                        * ParseVBMFile line, not BuildFaceCellGrid) */
    void  *plane;              /* +0x20  planes + idx*6 dwords */
    short  vertexCount;        /* +0x24 */
    short  unknown_26;         /* +0x26  upper half of the +0x24 dword */
    void  *vertices;           /* +0x28  vertex-ptr array, vertexCount dwords */
    char  *vertexColors;       /* +0x2c  3 bytes/vertex, stored backwards */
    char  *triangleIndices;    /* +0x30  3 bytes/(vertexCount-2), fan order */
    void  *texSys;             /* +0x34  texsys + idx*7 dwords */
    short  textureId;          /* +0x38  bounds-checked < textureCount */
    short  width;              /* +0x3a  lightmap width */
    short  height;             /* +0x3c  lightmap height */
    short  unknown_3e;         /* +0x3e */
    float  uv[4];              /* +0x40 */
    float  f50;                /* +0x50 */
    void  *lightmap;           /* +0x54  LightmapBlob, RLE in place */
    void  *mipCache[4];        /* +0x58  surfcache pointers per mip (tag 0xd) */
    short  dimCount;           /* +0x68  abs() of a possibly negative file value */
    short  unknown_6a;         /* +0x6a  upper half of the +0x68 dword */
    void  *dims;               /* +0x6c  VbmDimRef[dimCount], 8 bytes each */
    char  *dimColors;          /* +0x70  dimCount*vertexCount*3 bytes, else 0 */
    short  mungePending;       /* +0x74  set by renderer light-style pass; tested/cleared by MungeTexture */
    short  unknown_76;         /* +0x76 */
    int    lightStamp;         /* +0x78  int32 light-generation stamp; written =
                                        * DAT_006bc5d0 frame counter by the renderer
                                        * light-style pass. NOT compared by
                                        * MungeTexture (it never touches +0x78).
                                        * Was typed void* and named owner;
                                        * textures-audit corrected the reading. */
    char   unknown_7c;         /* +0x7c */
    char   expandedCount;      /* +0x7d  fan-triangle count, written as (char)n+2 */
    char   unknown_7e[2];      /* +0x7e */
    char  *expandedIndices;    /* +0x80  expandedCount bytes, fan order */
    int    zeroed_84;          /* +0x84  written 0 by the loader */
} rface_t;                     /* 136 bytes */

/* bsp_node_t — runtime 92 (0x5c). On-disk 44 = 12 shorts + 10 short-as-float.
 * Runtime tail holds loader-computed bounding boxes. */
typedef struct bsp_node_t {
    short  posChild;           /* +0x00 */
    short  negChild;           /* +0x02 */
    short  plane;              /* +0x04 */
    short  numFacesSubtree;    /* +0x06 */
    short  frontFirst;         /* +0x08 */
    short  frontNum;           /* +0x0a */
    short  backFirst;          /* +0x0c */
    short  backNum;            /* +0x0e */
    short  agreeFirst;         /* +0x10 */
    short  agreeNum;           /* +0x12 */
    short  disagreeFirst;      /* +0x14 */
    short  disagreeNum;        /* +0x16 */
    float  bbMin[3];           /* +0x18 */
    float  bbMax[3];           /* +0x24 */
    float  bsCenter[3];        /* +0x30 */
    float  bsRadius;           /* +0x3c */
    int    reserved[7];        /* +0x40  computed tail to 0x5c */
} bsp_node_t;                  /* 92 bytes */

/* actor_t - runtime STRIDE 28 (0x1c). NOT a count*0x1c allocation: the loader
 * MM_TagMallocs a fixed 200000-byte "vbm_wactors" arena and carves
 * actorCount*0x1c out of it (cursor += 7 dwords). On-disk 20 + 4*kv.
 * Fields not resolved. */
typedef struct actor_t {
    int    data[7];            /* +0x00  runtime actor record (stride proven) */
} actor_t;                     /* 28 bytes (arena stride, not an allocation) */

/* polyentity_t — runtime 236 (0xec). On-disk 4. Fields not resolved. */
typedef struct polyentity_t {
    int    data[59];           /* +0x00  runtime polyentity (size proven) */
} polyentity_t;                /* 236 bytes */

/* dimmer_t — runtime 48 (0x30). On-disk 36. Fields not resolved. */
typedef struct dimmer_t {
    int    data[12];           /* +0x00  runtime dimmer (size proven) */
} dimmer_t;                    /* 48 bytes */

/* ---- VPK / resource layer ----------------------------------------------
 * Proven by VPK_LookupFile (FUN_00470370), RES_LoadResource (FUN_0046fa80)
 * (loader-validation.md 2.2). Confidence: confirmed. */

/* pack descriptor — stride 0x40 (64). DAT_006c9fc0. Proven by RES_MountPack
 * (0x470ef0) write sequence and the raw-fd consumers in RES_LoadResource
 * (0x46fa80): the +0x3c slot holds the result of _open (DISK_Open 0x433550) and
 * is used only by _lseek/_read/_close, so it is an int file descriptor, not a
 * FILE*. path is 56 bytes (strncpy limit 0x37 occupies +0x00..+0x37); a 60-byte
 * path would overlap isPack@+0x38. Confidence: confirmed. */
typedef struct vpk_packdesc_t {
    char   path[56];           /* +0x00  pack path/title (strncpy ...,0x37) */
    int    isPack;             /* +0x38  1=pack, 0=loose dir, -1=free slot */
    int    fd;                 /* +0x3c  _open descriptor, -1 if unused */
} vpk_packdesc_t;              /* 64 bytes */

/* in-memory VPK index record - stride 0x4c (76). The on-disk packindex_t is
 * 64 B (name[55], compresstype@55, filepos@56, filelen@60); the loader expands
 * it to 76 B adding the owning-pack index and a dense directory id. The list is
 * a chained page list, NOT a hash table: dirId == page<<10 | slot, dense. */
typedef struct vpk_indexrec_t {
    char   name[56];           /* +0x00 */
    int    packIdx;            /* +0x38  index into pack-descriptor array */
    int    compresstype;       /* +0x3c  0 = stored, else RLE-compressed */
    int    filepos;            /* +0x40 */
    int    filelen;            /* +0x44 */
    int    dirId;              /* +0x48  dense dir id (page<<10 | slot) */
} vpk_indexrec_t;              /* 76 bytes */

/* resource-id record - stride 0x50 (80). DAT_006c9fb8. */
typedef struct res_idrec_t {
    char   name[56];           /* +0x00 */
    void  *dataPtr;            /* +0x38  loaded pointer (NULL if not resident) */
    int    refCount;           /* +0x3c  ++ on acquire, -- on release */
    int    state;              /* +0x40  0 = purgeable, 2 = pinned */
    int    dirId;              /* +0x44  directory-list id; -1 for synthetic */
    int    resId;              /* +0x48  dense res id (page<<10 | slot) */
    int    loadedSize;         /* +0x4c */
} res_idrec_t;                 /* 80 bytes */

/* ---- Zone allocator -----------------------------------------------------
 * Proven by MM_MallocFromZone (0x440140), MM_Free (0x440080), MM_TagMallocCore
 * (FUN_00440360) (loader-validation.md 5.2). Confidence: confirmed.
 * ZONEID magic = 0x1d4a11 (written at block+0x08 and at block+size-4). */

typedef struct zone_block_t {
    int    size;               /* +0x00  whole block incl. header */
    int    tag;                /* +0x04  0=free; 1..9 normal; >=10 purgable */
    int    zoneid;             /* +0x08  ZONEID magic 0x1d4a11 */
    void  *next;               /* +0x0c  next block */
    void  *prev;               /* +0x10  prev block */
    void  *userptr;            /* +0x14  back-ptr to caller var (2 if none) */
    char   tagname[16];        /* +0x18  tag name; first byte '@'/'*' = free */
} zone_block_t;                /* 40 bytes; user data at block+0x28 */

/* ---- Texture (.TEX) -----------------------------------------------------
 * rmiptex_t proven by VP_BuildTextureCache (FUN_00493b80)
 * (loader-validation.md 3.1). Confidence: confirmed for +0x00..+0x0c.
 * NOTE: size 20 is a FILE-FORMAT tiling size (the .TEX mip directory), not a
 * runtime allocation - the engine reads only +0x00..+0x0f and never +0x10. */

typedef struct rmiptex_t {
    short  width;              /* +0x00 */
    short  height;             /* +0x02 */
    int    mipOfs[4];          /* +0x04  byte offsets to mip levels. All four
                                        * are live: FUN_00484ab0 reads
                                        * mipOfs[DAT_006afc38] and the selector
                                        * takes 0..3 (textures-audit). */
} rmiptex_t;                   /* 20 bytes (format size, not an allocation) */

/* texture_runtime_t is the SAME record as rface_t seen through MungeTexture's
 * param_1 (proof: types/texture.md "MungeTexture" section - the single call
 * site passes DAT_006b5ca8, a pointer into the "Faces" array, and the offsets
 * below are rface_t offsets). Kept as a separate alias because the renderer
 * names differ; do not treat as a distinct 120-byte object. */
typedef struct texture_runtime_t {
    int    pad00[14];          /* +0x00  rface_t unknown_00/flags/unknown_08 */
    short  textureId;          /* +0x38  index into DAT_006b61c8 (stride 0x20) */
    short  width;              /* +0x3a */
    short  height;             /* +0x3c */
    short  pad3e;              /* +0x3e */
    int    pad40[5];           /* +0x40  rface_t uv[4] + f50 */
    void  *lightmap;           /* +0x54  LightmapBlob row-offset table (was
                                        * mis-named srcPixels) */
    void  *mipCache[4];        /* +0x58  surface-cache pointers per mip */
    short  dimCount;           /* +0x68  loader: dimmer count; MungeTexture uses the
                                        * same offset as a noise loop count - see the
                                        * overload caveat in types/texture.md */
    short  pad6a;              /* +0x6a */
    void  *dims;               /* +0x6c  VbmDimRef[dimCount] (was pad6c) */
    short  mungePending;       /* +0x74  tested then cleared by MungeTexture */
    short  pad76;              /* +0x76 */
    int    lightStamp;         /* +0x78  int32 light-generation stamp; renderer
                                        * writes the DAT_006bc5d0 frame counter
                                        * here. The comparing reader is not yet
                                        * pinned (was void* owner). */
} texture_runtime_t;

/* ---- Sprite / animation (.SFD / .SEQ) ----------------------------------
 * .SFD frame header proven by DR_DrawFont (FUN_00438f10) and the blitters
 * (loader-validation.md 4.1). .SEQ frame record proven by seq.md 1.4. */

/* .SFD frame record (pixels follow at +8). Size 8 is the on-disk header width
 * implied by file tiling and by the reads at +0x00..+0x06 in DR_DrawFont and
 * the blitters - it is a format fact, not a runtime allocation proof. */
typedef struct sfd_frame_t {
    short  width;              /* +0x00  also glyph advance for fonts */
    short  height;             /* +0x02 */
    short  originX;            /* +0x04 */
    short  originY;            /* +0x06 */
    /* +0x08  palettized pixel data; index 0 = transparent */
} sfd_frame_t;

/* .SEQ precache/frame record — stride 24 (seq.md 1.4). Confidence: confirmed. */
typedef struct seq_frame_t {
    int    sfdIndex;           /* +0x00  -1 = default.sfd */
    int    frameIndex;         /* +0x04  frame within that .sfd */
    int    soundId;            /* +0x08  -1 = none */
    int    next;               /* +0x0c  next frame precache index; -1 = end */
    float  duration;           /* +0x10  seconds to hold */
    int    renderFlags;        /* +0x14  low16 = flags, high16 = sprtype idx */
} seq_frame_t;                 /* 24 bytes */
