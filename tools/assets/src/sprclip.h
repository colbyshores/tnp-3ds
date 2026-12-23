/* sprclip.h — .SFD writer and reader (research/notes/formats/sfd.md; behaviour
 * specified by SPRCLIP.POC).
 * Provenance: spec-derived (sfd.md; behaviour of SPRCLIP.POC). */
#ifndef TNP_TOOL_SPRCLIP_H
#define TNP_TOOL_SPRCLIP_H

#include "image.h"

typedef struct {
    int      w, h, ox, oy;
    uint8_t *px;                  /* w*h indices, owned */
} sfd_frame_t;

typedef struct {
    int          n, cap;
    sfd_frame_t *f;
} sfd_t;

void sfd_free(sfd_t *s);

/* Copy the rectangle x,y,w,h of an image as one more frame. (ox, oy) is the
 * anchor relative to the rectangle. With trim, transparent borders are cut and
 * the anchor moved to match; a wholly transparent rectangle becomes the single
 * pixel at its lower right corner, as the original leaves it. Without trim the
 * rectangle may be empty. */
int  sfd_add(sfd_t *s, const image_t *im, int x, int y, int w, int h,
             int ox, int oy, int trim, tool_err err);

/* Find the frame the original's way: a one-pixel box drawn in colour 255, with
 * one more pixel of 255 touching its lower edge from below (anchor x) and one
 * touching its right edge from outside (anchor y). The frame is the inside of
 * the box, trimmed. */
int  sfd_add_marked(sfd_t *s, const image_t *im, tool_err err);

int  sfd_encode(const sfd_t *s, outbuf_t *out, tool_err err);
int  sfd_decode(const uint8_t *d, size_t n, sfd_t *s, tool_err err);

/* Build from a clip description. `load` opens the images it names. */
typedef int (*sfd_image_fn)(void *user, const char *name, image_t *im, tool_err err);
int  sfd_from_script(const char *text, size_t len, sfd_image_fn load, void *user,
                     const uint8_t pal[PAL_BYTES], int keep, long key,
                     sfd_t *out, tool_err err);

/* The sfd_image_fn for files; `user` is the directory they are relative to. */
int  sfd_image_file(void *user, const char *name, image_t *im, tool_err err);

/* The reverse: one sheet holding every frame, and the description that clips
 * it back out of `image_name`. */
int  sfd_to_script(const sfd_t *s, const char *image_name, image_t *sheet,
                   outbuf_t *script, tool_err err);

#endif /* TNP_TOOL_SPRCLIP_H */
