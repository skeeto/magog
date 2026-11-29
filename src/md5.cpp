// MD5 (RFC 1321), incremental, for checking downloads against GOG's
// checksum XML
// This is free and unencumbered software released into the public domain.

struct Md5 {
    u32 h[4];
    u8  block[64];
    i64 len;     // bytes so far
};

struct Md5Sum {
    u8 b[16];
};

static Md5 md5init()
{
    Md5 m = {};
    m.h[0] = 0x67452301;
    m.h[1] = 0xefcdab89;
    m.h[2] = 0x98badcfe;
    m.h[3] = 0x10325476;
    return m;
}

// Optimized even in Debug builds, which must still keep up with a disk
// (GCC only: clang has no such attribute)
#if __GNUC__ && !__clang__
__attribute((optimize("O2")))
#endif
static void md5block(u32 *h, u8 *p)
{
    static u32 const k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee,
        0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
        0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
        0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
        0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
        0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
        0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039,
        0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
    };
    static u8 const s[16] = {
        7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21,
    };

    u32 w[16];
    for (i32 i = 0; i < 16; i++) {
        w[i] = (u32)p[4*i+0]       | (u32)p[4*i+1]<<8 |
               (u32)p[4*i+2] << 16 | (u32)p[4*i+3]<<24;
    }
    u32 a = h[0];
    u32 b = h[1];
    u32 c = h[2];
    u32 d = h[3];
    for (i32 i = 0; i < 64; i++) {
        u32 f = 0;
        i32 g = 0;
        switch (i >> 4) {
        case 0: f = (b&c) | (~b&d); g = i;            break;
        case 1: f = (d&b) | (~d&c); g = (5*i + 1)&15; break;
        case 2: f = b ^ c ^ d;      g = (3*i + 5)&15; break;
        case 3: f = c ^ (b | ~d);   g = (7*i)&15;     break;
        }
        f += a + k[i] + w[g];
        i32 r = s[(i>>4)*4 + (i&3)];
        a = d;
        d = c;
        c = b;
        b += f<<r | f>>(32 - r);
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
}

static void md5update(Md5 *m, Str data)
{
    iz i    = 0;
    iz fill = (iz)(m->len & 63);
    m->len += data.len;
    if (fill) {
        for (; i<data.len && fill<64; i++) {
            m->block[fill++] = data[i];
        }
        if (fill < 64) {
            return;
        }
        md5block(m->h, m->block);
    }
    for (; data.len-i >= 64; i += 64) {
        md5block(m->h, data.data+i);
    }
    for (iz j = 0; i < data.len; i++, j++) {
        m->block[j] = data[i];
    }
}

static Md5Sum md5final(Md5 *m)
{
    u64 bits = (u64)m->len * 8;
    u8  pad[72] = {0x80};
    iz  fill    = (iz)(m->len & 63);
    iz  npad    = (fill<56 ? 56 : 120) - fill;
    for (i32 i = 0; i < 8; i++) {
        pad[npad+i] = (u8)(bits >> (8*i));
    }
    md5update(m, {pad, npad+8});

    Md5Sum r = {};
    for (i32 i = 0; i < 16; i++) {
        r.b[i] = (u8)(m->h[i/4] >> (8*(i%4)));
    }
    return r;
}

static Md5Sum md5(Str data)
{
    Md5 m = md5init();
    md5update(&m, data);
    return md5final(&m);
}

// Lowercase hex, as GOG writes it.
static Str md5hex(Arena *a, Md5Sum s)
{
    static u8 const digits[] = "0123456789abcdef";
    Str r = {};
    r.data = alloc<u8>(a, 32);
    r.len  = 32;
    for (i32 i = 0; i < 16; i++) {
        r.data[2*i+0] = digits[s.b[i]>>4];
        r.data[2*i+1] = digits[s.b[i]&15];
    }
    return r;
}
