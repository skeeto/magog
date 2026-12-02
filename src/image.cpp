// Images: a PNG's pixels, decoded by Wuffs (wuffs.c, a translation unit
// of its own, in C), into RGBA, and shrunk to an icon's size
//
// The input comes from GOG's image servers, so it is untrusted. Wuffs is
// memory-safe by construction and never allocates: its decoder's state,
// the pixels and its work buffer come from the arena, sized from the
// header and checked against IMAGE_EDGE and the arena's room before any
// are allocated. After prospero's src/image.cpp.
//
// This is free and unencumbered software released into the public domain.

struct WuffsHead {
    i32         width;
    i32         height;
    iz          worklen;  // bytes of work buffer the decode needs
    char const *err;      // Wuffs' status message, null if none
};

extern "C" {
    iz          wuffsstate(void);
    WuffsHead   wuffshead(void *state, u8 *data, iz len);
    char const *wuffsdecode(void *state, u8 *rgba, u8 *work, iz worklen);
}

enum : i32 {
    IMAGE_EDGE = 4096,  // pixels on a side, at most
};

struct Image {
    u8 *rgba;    // width*height pixels, not premultiplied, top row first
    i32 width;
    i32 height;
    Str err;     // static text, null on success
};

struct alignas(16) WuffsBlock {
    u8 b[16];
};

static b32 ispng(Str d)
{
    return startswith(d, "\x89PNG\r\n\x1a\n");
}

// Decode a PNG into a. On failure, nothing stays allocated.
static Image decodepng(Arena *a, Str data)
{
    Image r = {};
    if (!ispng(data)) {
        r.err = "not a PNG";
        return r;
    }
    Arena save  = *a;
    iz    slen  = wuffsstate();
    void *state = alloc<WuffsBlock>(a, (slen + 15)/16);
    WuffsHead h = wuffshead(state, data.data, data.len);
    if (h.err) {
        *a = save;
        r.err = "unreadable PNG";
        return r;
    }
    if (h.width<1 || h.height<1 || h.width>IMAGE_EDGE || h.height>IMAGE_EDGE) {
        *a = save;
        r.err = "PNG too large";
        return r;
    }
    iz npix = (iz)h.width * h.height * 4;
    if (!fits(a, npix + h.worklen + 64)) {
        *a = save;
        r.err = "PNG too large";
        return r;
    }
    u8 *rgba = alloc<u8>(a, npix);  // an APNG's frame may not cover it
    u8 *work = h.worklen ? allocbytes(a, h.worklen) : 0;
    if (wuffsdecode(state, rgba, work, h.worklen)) {
        *a = save;
        r.err = "unreadable PNG";
        return r;
    }
    r.rgba   = rgba;
    r.width  = h.width;
    r.height = h.height;
    return r;
}

// Shrink (or stretch) to size by size pixels by area averaging, with
// alpha weighting, so transparent edges don't darken. Into a.
static u8 *resample(Arena *a, Image src, i32 size)
{
    u8 *dst = allocbytes(a, (iz)size*size*4);
    for (i32 y = 0; y < size; y++) {
        // Source rows [y0, y1) in fixed point with 8 fraction bits
        i64 y0 = (i64)y * src.height * 256 / size;
        i64 y1 = (i64)(y+1) * src.height * 256 / size;
        for (i32 x = 0; x < size; x++) {
            i64 x0 = (i64)x * src.width * 256 / size;
            i64 x1 = (i64)(x+1) * src.width * 256 / size;
            i64 sum[4] = {};
            i64 wsum   = 0;
            for (i64 sy = y0>>8; sy < (y1+255)>>8 && sy < src.height; sy++) {
                i64 wy = (sy+1)*256 < y1 ? (sy+1)*256 : y1;
                wy    -= sy*256 > y0 ? sy*256 : y0;
                for (i64 sx = x0>>8; sx < (x1+255)>>8 && sx < src.width; sx++) {
                    i64 wx = (sx+1)*256 < x1 ? (sx+1)*256 : x1;
                    wx    -= sx*256 > x0 ? sx*256 : x0;
                    u8 *p  = src.rgba + (sy*src.width + sx)*4;
                    i64 w  = wx * wy;
                    i64 wa = w * p[3];
                    sum[0] += wa * p[0];
                    sum[1] += wa * p[1];
                    sum[2] += wa * p[2];
                    sum[3] += wa;
                    wsum   += w;
                }
            }
            u8 *q = dst + ((iz)y*size + x)*4;
            if (sum[3]) {
                for (i32 c = 0; c < 3; c++) {
                    q[c] = (u8)((sum[c] + sum[3]/2) / sum[3]);
                }
            } else {
                q[0] = q[1] = q[2] = 0;
            }
            q[3] = (u8)(wsum ? (sum[3] + wsum/2) / wsum : 0);
        }
    }
    return dst;
}
