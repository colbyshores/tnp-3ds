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
 * confirmed. The loader freads 0x68=104 bytes; collDataOffset(+104) is never
 * read; lightMapOffset(+48) is read but never used (lightmaps are reached via
 * the per-face back-patched lightmapFileOffset). majorVersion must be 10. */
typedef struct vbm_header_t {
    char   nameId[4];          /* +0x00  "VBM " magic */
    short  majorVersion;       /* +0x04  must == 10 */
    short  minorVersion;       /* +0x06  not validated by loader */
    int    fileSize;           /* +0x08  not referenced */
    int    textureCount;       /* +0x0c  alloc *32 */
    int    textureNameOffset;  /* +0x10 */
    int    kvCount;            /* +0x14  alloc *64 */
    int    kvOffset;           /* +0x18 */
    int    vertexCount;        /* +0x1c  alloc *12 */
    int    vertexOffset;       /* +0x20 */
    int    planeCount;         /* +0x24  alloc *24 */
    int    planeOffset;        /* +0x28 */
    int    faceCount;          /* +0x2c  alloc *0x88 */
    int    lightMapOffset;     /* +0x30  read but unused */
    int    faceOffset;         /* +0x34 */
    int    textureSystemCount; /* +0x38  alloc *28 */
    int    textureSystemOffset;/* +0x3c */
    int    bspCount;           /* +0x40  alloc *0x5c */
    int    bspOffset;          /* +0x44 */
    int    actorCount;         /* +0x48  alloc *0x1c */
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

/* rplane_t — runtime 24 (0x18). On-disk 16 = normal[3]+dist. */
typedef struct rplane_t {
    float  normal[3];          /* +0x00 */
    float  dist;               /* +0x0c */
    int    reserved[2];        /* +0x10  runtime tail (size proven, fields not) */
} rplane_t;                    /* 24 bytes */

/* texture_system_t — runtime 28 (0x1c). On-disk 24 = 6 floats. */
typedef struct texture_system_t {
    float  uv[6];              /* +0x00  six floats (scale/skew/offset) */
    int    reserved;           /* +0x18  runtime tail */
} texture_system_t;            /* 28 bytes */

/* rface_t — runtime 136 (0x88). Field offsets confirmed
 * (loader-validation.md 1.2). On-disk record = 42 + 5*nV + 3*nV*nD. */
typedef struct rface_t {
    int    pad00;              /* +0x00 */
    int    flags;              /* +0x04 */
    int    pad08[6];           /* +0x08 */
    void  *plane;              /* +0x20  planes + idx*6 */
    short  nVertices;          /* +0x24 */
    short  pad26;              /* +0x26 */
    void  *vertices;           /* +0x28  vertex-ptr array */
    void  *colors;             /* +0x2c  per-vertex colorrgb */
    int    pad30;              /* +0x30 */
    void  *texsys;             /* +0x34  texsys + idx*7 */
    short  lightmapTexture;    /* +0x38  lightmap.texture (< textureCount) */
    short  samplesU;           /* +0x3a */
    short  samplesV;           /* +0x3c */
    short  pad3e;              /* +0x3e */
    float  originU;            /* +0x40 */
    float  originV;            /* +0x44 */
    float  surfaceOrigin[3];   /* +0x48  x,y,z */
    int    pad54[5];           /* +0x54 */
    short  nDimmers;           /* +0x68  (negated at load if <0) */
    short  pad6a;              /* +0x6a */
    int    pad6c;              /* +0x6c */
    void  *dimColors;          /* +0x70  per-dimmer colorrgb */
    int    reserved[5];        /* +0x74  tail to 0x88 */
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

/* actor_t — runtime 28 (0x1c). On-disk 20 + 4*kv. Fields not resolved. */
typedef struct actor_t {
    int    data[7];            /* +0x00  runtime actor record (size proven) */
} actor_t;                     /* 28 bytes */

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

/* pack descriptor — stride 0x40 (64). DAT_006c9fc0. */
typedef struct vpk_packdesc_t {
    char   path[60];           /* +0x00  pack path/title */
    void  *file;               /* +0x3c  FILE* */
} vpk_packdesc_t;              /* 64 bytes */

/* in-memory VPK index record — stride 0x4c (76). The on-disk packindex_t is
 * 64 B (name[55], compresstype@55, filepos@56, filelen@60); the loader expands
 * it to 76 B adding the owning-pack index and a hash-slot id. */
typedef struct vpk_indexrec_t {
    char   name[56];           /* +0x00 */
    int    packIdx;            /* +0x38  index into pack-descriptor array */
    int    compresstype;       /* +0x3c  0 = stored, else RLE-compressed */
    int    filepos;            /* +0x40 */
    int    filelen;            /* +0x44 */
    int    hashId;             /* +0x48  hash-slot id */
} vpk_indexrec_t;              /* 76 bytes */

/* resource-id record — stride 0x50 (80). DAT_006c9fb8. */
typedef struct res_idrec_t {
    char   name[56];           /* +0x00 */
    void  *dataPtr;            /* +0x38  loaded pointer (NULL if not resident) */
    int    pad3c[2];           /* +0x3c */
    int    indexHashId;        /* +0x44 */
    int    resId;              /* +0x48 */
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
 * (loader-validation.md 3.1). Confidence: confirmed. */

typedef struct rmiptex_t {
    short  width;              /* +0x00 */
    short  height;             /* +0x02 */
    int    mipOfs[4];          /* +0x04  byte offsets to 4 mip levels */
} rmiptex_t;                   /* 20 bytes */

/* runtime texture struct (MungeTexture param_1) — partial, offsets confirmed
 * (loader-validation.md 3.2). Confidence: confirmed for listed fields. */
typedef struct texture_runtime_t {
    int    pad00[14];          /* +0x00 */
    short  textureId;          /* +0x38  index into DAT_006b61c8 (stride 0x20) */
    short  width;              /* +0x3a */
    short  height;             /* +0x3c */
    short  pad3e;              /* +0x3e */
    int    pad40[5];           /* +0x40 */
    void  *srcPixels;          /* +0x54  source mip pixel data */
    void  *mipCache[4];        /* +0x58  surface-cache pointers per mip */
    short  frameCount;         /* +0x68  animated-texture frame count */
    short  pad6a;              /* +0x6a */
    int    pad6c;              /* +0x6c */
    short  flag74;             /* +0x74 */
    short  pad76;              /* +0x76 */
    void  *colormapOverride;   /* +0x78 */
} texture_runtime_t;

/* ---- Sprite / animation (.SFD / .SEQ) ----------------------------------
 * .SFD frame header proven by DR_DrawFont (FUN_00438f10) and the blitters
 * (loader-validation.md 4.1). .SEQ frame record proven by seq.md 1.4. */

/* .SFD frame record (pixels follow at +8). */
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
