// Safe file system changes: every name that comes from GOG, and every
// change under a library folder, passes through here
// This is free and unencumbered software released into the public domain.

// Whether name is usable as one path component on every platform magog
// supports, with no way to reach outside its directory: not empty, "."
// or "..", none of <>:"/\|?* or control characters, no trailing dot or
// space, not a Windows device name (with or without an extension),
// valid UTF-8, and at most 255 UTF-16 units.
static b32 safename(Str name)
{
    if (!name.len || name=="." || name=="..") {
        return 0;
    }
    u8 last = name[name.len-1];
    if (last=='.' || last==' ') {
        return 0;
    }

    iz units = 0;
    for (iz i = 0; i < name.len;) {
        u8 c = name[i];
        if (c<0x20 || c==0x7f) {
            return 0;
        }
        switch (c) {
        case '<': case '>': case ':': case '"': case '/':
        case '\\': case '|': case '?': case '*':
            return 0;
        }
        // utf8decode passes invalid bytes through, so check strictly:
        // no stray bytes, overlong forms, surrogates or values past
        // U+10FFFF
        iz  at  = i;
        i32 r   = utf8decode(name, &i);
        iz  n   = i - at;
        i32 min = n==2 ? 0x80 : n==3 ? 0x800 : n==4 ? 0x10000 : 0;
        if ((c>=0x80 && n==1) || r<min || r>0x10ffff || (r>=0xd800 && r<=0xdfff)) {
            return 0;
        }
        units += r>0xffff ? 2 : 1;
    }
    if (units > 255) {
        return 0;
    }

    // Device names: the part before the first dot, ignoring trailing
    // spaces, as Windows compares them
    Str stem = trimright(cut(name, '.').head);
    static Str devices[] = {"con", "prn", "aux", "nul", "conin$", "conout$"};
    for (iz i = 0; i < countof(devices); i++) {
        if (equalfold(stem, devices[i])) return 0;
    }
    if (stem.len==4 && (equalfold(takehead(stem, 3), "com") ||
                        equalfold(takehead(stem, 3), "lpt"))) {
        u8 d = stem[3];
        if (d>='0' && d<='9') return 0;
    }
    // COM and LPT with superscript 1, 2 or 3 (U+00B9, U+00B2, U+00B3)
    if (stem.len==5 && (equalfold(takehead(stem, 3), "com") ||
                        equalfold(takehead(stem, 3), "lpt")) &&
            stem[3]==0xc2 && (stem[4]==0xb9 || stem[4]==0xb2 || stem[4]==0xb3)) {
        return 0;
    }
    return 1;
}
