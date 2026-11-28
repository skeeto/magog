// wuffs: PNG decoding through Google's Wuffs, a translation unit of its
// own, in C, so that Wuffs and its system headers stay out of the core,
// which reaches it through these few functions (image.cpp)
//
// Wuffs (github.com/google/wuffs, Apache-2.0 OR MIT) is fetched as its
// single-file release, wuffs-v0.4.c, which CMake puts on the include
// path. Only the PNG decoder is compiled, with what it needs. Every
// function is static but these, and all memory comes from the caller,
// sized by wuffsstate and by the header's worklen: Wuffs itself never
// allocates. After prospero's src/wuffs.c.
//   $ cc -c -O2 -I build/_deps/wuffs-src src/wuffs.c
//
// This is free and unencumbered software released into the public domain.
#define WUFFS_IMPLEMENTATION
#define WUFFS_CONFIG__STATIC_FUNCTIONS
#define WUFFS_CONFIG__MODULES
#define WUFFS_CONFIG__MODULE__BASE
#define WUFFS_CONFIG__MODULE__ADLER32
#define WUFFS_CONFIG__MODULE__CRC32
#define WUFFS_CONFIG__MODULE__DEFLATE
#define WUFFS_CONFIG__MODULE__PNG
#define WUFFS_CONFIG__MODULE__ZLIB
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ENABLE_ALLOWLIST
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ALLOW_RGBA_NONPREMUL
#include <stddef.h>
#include <stdlib.h>
// Wuffs' allocating constructors, which are never called, name calloc
// and free, which the CRT-free build has not: nothing then
#define calloc(n, size) ((void *)0)
#define free(p)         ((void)(p))
#include "wuffs-v0.4.c"

typedef struct {
    int32_t     width;
    int32_t     height;
    ptrdiff_t   worklen;  // bytes of work buffer the decode needs
    char const *err;      // Wuffs' status message, null if none
} WuffsHead;

// What a decode keeps between its header and its pixels, at the start
// of the caller's state, the decoder after it.
typedef struct {
    wuffs_base__io_buffer src;
    uint32_t              width;
    uint32_t              height;
} State;

enum { STATEHEAD = (sizeof(State) + 15) & ~(size_t)15 };

// Bytes of state a PNG decode needs, zeroed and 16-byte aligned.
ptrdiff_t wuffsstate(void)
{
    return (ptrdiff_t)(STATEHEAD + sizeof__wuffs_png__decoder());
}

static char const *errof(wuffs_base__status s)
{
    return s.repr ? s.repr : "#wuffs: unknown error";
}

// Start a decode of the PNG in data (kept until wuffsdecode), in state,
// zeroed, of wuffsstate() bytes: its size, and its work buffer's.
WuffsHead wuffshead(void *state, uint8_t *data, ptrdiff_t len)
{
    WuffsHead r = {0};
    State    *s = state;
    void     *d = (char *)state + STATEHEAD;
    wuffs_base__status st = wuffs_png__decoder__initialize(
        d, sizeof__wuffs_png__decoder(), WUFFS_VERSION,
        WUFFS_INITIALIZE__ALREADY_ZEROED
    );
    if (!wuffs_base__status__is_ok(&st)) {
        r.err = errof(st);
        return r;
    }
    s->src = wuffs_base__ptr_u8__reader(data, (size_t)len, 1);
    wuffs_base__image_config ic = {0};
    st = wuffs_png__decoder__decode_image_config(d, &ic, &s->src);
    if (!wuffs_base__status__is_ok(&st)) {
        r.err = errof(st);
        return r;
    }
    s->width  = wuffs_base__pixel_config__width(&ic.pixcfg);
    s->height = wuffs_base__pixel_config__height(&ic.pixcfg);
    uint64_t work = wuffs_png__decoder__workbuf_len(d).max_incl;
    if (s->width>0x7fffffff || s->height>0x7fffffff || work>PTRDIFF_MAX/2) {
        r.err = "#wuffs: too large";
        return r;
    }
    r.width   = (int32_t)s->width;
    r.height  = (int32_t)s->height;
    r.worklen = (ptrdiff_t)work;
    return r;
}

// Decode the image wuffshead started into rgba, width*height pixels,
// RGBA, not premultiplied, top row first. Returns Wuffs' error, or null.
char const *wuffsdecode(void *state, uint8_t *rgba, uint8_t *work, ptrdiff_t worklen)
{
    State *s = state;
    void  *d = (char *)state + STATEHEAD;
    wuffs_base__pixel_config pc = {0};
    wuffs_base__pixel_config__set(
        &pc, WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL,
        WUFFS_BASE__PIXEL_SUBSAMPLING__NONE, s->width, s->height
    );
    wuffs_base__pixel_buffer pb = {0};
    uint64_t len = (uint64_t)s->width * s->height * 4;
    wuffs_base__status st = wuffs_base__pixel_buffer__set_from_slice(
        &pb, &pc, wuffs_base__make_slice_u8(rgba, (size_t)len)
    );
    if (!wuffs_base__status__is_ok(&st)) {
        return errof(st);
    }
    st = wuffs_png__decoder__decode_frame(
        d, &pb, &s->src, WUFFS_BASE__PIXEL_BLEND__SRC,
        wuffs_base__make_slice_u8(work, (size_t)worklen), 0
    );
    return st.repr ? errof(st) : 0;
}
