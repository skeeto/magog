// Game icons: GOG's 128 px PNGs, kept raw in cache/icons/<id>.png,
// decoded by Wuffs and shrunk to ICON_PX on a NET worker (JOB_ICON), then
// uploaded as one ImGui user texture each
//
// The addresses come from cache/icons.json, which sync writes. Icons are
// requested as rows are drawn, visible ones first, and the rest after in
// listing order, a few at a time. Their pixels and texture records live
// in one Region for the run: icons never go away, so no texture is ever
// destroyed. A tinted square with the title's initial stands in until
// one arrives, or for good if there is none.
//
// This is free and unencumbered software released into the public domain.

enum : u8 {
    ICONST_NONE,
    ICONST_ASKED,
    ICONST_READY,
    ICONST_FAILED,
};

enum : i32 {
    ICON_INFLIGHT = 6,   // jobs at once
    ICON_TRIES    = 2,   // per icon per run
};

struct Icon {
    ImTextureData *td;
    Str            url;
    u8             state;
    u8             tries;
    b32            wanted;  // drawn this frame without a texture
};

struct Icons {
    Region   *region;
    Arena     mem;
    Map<i32> *byid;     // game id to index
    Icon     *icons;    // per game of the library they were made for
    i64      *ids;
    iz        len;
    i32       inflight;
    iz        next;     // the background's next candidate
};

// Icons for a new library: what was loaded is kept, by game id.
static void iconsfor(Icons *ic, App *app, Arena scratch, Library *lib)
{
    if (!ic->region) {
        ic->region = os_reserve(app->os, (iz)256<<20);
        if (!ic->region) return;
        ic->mem = newarena(ic->region);
    }
    Icon *old    = ic->icons;
    i64  *oldids = ic->ids;
    iz    oldlen = ic->len;

    // The addresses, by game id
    Str       src   = os_read(app->os, &scratch, iconspath(app, &scratch), 1<<22);
    JsonDoc   doc   = jsonparse(&scratch, src.data ? src : Str{"{}"});
    Map<Str> *urls  = 0;
    for (Json *p = doc.root ? doc.root->child : 0; p; p = p->next) {
        Str url = jsonstr(p);
        if (iconurlok(url)) {
            *upsert(&urls, p->key, &scratch) = url;
        }
    }

    Map<i32> *byid = 0;
    Icon     *icons = alloc<Icon>(&ic->mem, lib->games.len);
    i64      *ids   = alloc<i64>(&ic->mem, lib->games.len);
    Map<i32> *was   = ic->byid;
    for (iz i = 0; i < lib->games.len; i++) {
        i64 id = lib->games[i].id;
        u8  kb[24];
        Str key = idkeyin(kb, id);
        ids[i] = id;
        *upsert(&byid, clone(&ic->mem, key), &ic->mem) = (i32)i;
        i32 *prev = upsert(&was, key, 0);
        if (prev && *prev<oldlen && oldids[*prev]==id) {
            icons[i] = old[*prev];  // an answer still to come counts too
            icons[i].wanted = 0;
        }
        Str *url = upsert(&urls, key, 0);
        if (url && icons[i].state!=ICONST_READY && !icons[i].url.len) {
            icons[i].url = clone(&ic->mem, *url);
        }
    }
    ic->byid  = byid;
    ic->icons = icons;
    ic->ids   = ids;
    ic->len   = lib->games.len;
    ic->next  = 0;
}

// An icon's pixels arrived (JOB_ICON): make its texture.
static void iconready(Icons *ic, i64 id, Str rgba, b32 ok)
{
    u8   kb[24];
    i32 *at = upsert(&ic->byid, idkeyin(kb, id), 0);
    ic->inflight -= ic->inflight > 0;
    if (!at) {
        return;
    }
    Icon *icon = ic->icons + *at;
    if (!ok || rgba.len!=(iz)ICON_PX*ICON_PX*4 || !fits(&ic->mem, rgba.len + 4096)) {
        icon->state = icon->tries<ICON_TRIES ? ICONST_NONE : ICONST_FAILED;
        return;
    }
    u8 *px = allocbytes(&ic->mem, rgba.len);
    copybytes(px, rgba.data, rgba.len);
    ImTextureData *td = IM_PLACEMENT_NEW(alloc<ImTextureData>(&ic->mem)) ImTextureData;
    td->Format        = ImTextureFormat_RGBA32;
    td->Width         = ICON_PX;
    td->Height        = ICON_PX;
    td->BytesPerPixel = 4;
    td->Pixels        = px;
    td->UseColors     = 1;
    td->UsedRect.w    = (unsigned short)ICON_PX;
    td->UsedRect.h    = (unsigned short)ICON_PX;
    td->UpdateRect.x  = (unsigned short)~0;
    td->UpdateRect.y  = (unsigned short)~0;
    td->Status        = ImTextureStatus_WantCreate;
    ImGui::RegisterUserTexture(td);
    icon->td    = td;
    icon->state = ICONST_READY;
}

// Ask for icons, those drawn without one first, then the rest in order,
// up to ICON_INFLIGHT at once. enqueue gives 0 when a pool's queue is
// full: tried again next time.
static void iconsask(Icons *ic, Engine *e, Task *t)
{
    for (i32 pass = 0; pass < 2 && ic->inflight<ICON_INFLIGHT; pass++) {
        iz i = pass ? ic->next : 0;
        for (; i<ic->len && ic->inflight<ICON_INFLIGHT; i++) {
            Icon *icon = ic->icons + i;
            if (icon->state!=ICONST_NONE || !icon->url.len || icon->url.len>JOB_BYTES ||
                    (!pass && !icon->wanted)) {
                continue;
            }
            JobSpec j = {};
            j.kind = JOB_ICON;
            j.s[0] = icon->url;
            j.n[0] = ic->ids[i];
            if (!enqueue(e, t, POOL_NET, j)) {
                return;
            }
            icon->state = ICONST_ASKED;
            icon->tries++;
            ic->inflight++;
        }
        if (pass) {
            ic->next = i;
        }
    }
    for (iz i = 0; i < ic->len; i++) {
        ic->icons[i].wanted = 0;
    }
}

// Draw a game's icon at p, size px on a side: its texture, or a tinted
// rounded square with the title's first letter.
static void drawicon(Icons *ic, ImDrawList *dl, ImVec2 p, f32 size, i32 game,
                     Str title, ImFont *font)
{
    Icon  *icon = game>=0 && game<ic->len ? ic->icons+game : 0;
    ImVec2 q    = ImVec2(p.x+size, p.y+size);
    f32    r    = size * 0.18f;
    if (icon && icon->state==ICONST_READY) {
        ImTextureRef ref;
        ref._TexData = icon->td;
        dl->AddImageRounded(ref, p, q, ImVec2(0, 0), ImVec2(1, 1), 0xffffffff, r);
        return;
    }
    if (icon && icon->state==ICONST_NONE) {
        icon->wanted = 1;
    }
    u64 h    = hash(title);
    u32 tint = icontints[h % countof(icontints)];
    dl->AddRectFilled(p, q, tint, r);
    u8  letter[4] = {'?'};
    iz  n         = 1;
    for (iz i = 0; i < title.len; i++) {
        if (alnum(title[i])) {
            letter[0] = (u8)(title[i]>='a' && title[i]<='z' ? title[i]-32 : title[i]);
            break;
        }
    }
    f32    fs = size * 0.55f;
    ImVec2 ts = font->CalcTextSizeA(fs, 1e9f, 0, (char *)letter, (char *)letter+n);
    ImVec2 at = ImVec2(p.x + (size-ts.x)/2, p.y + (size-ts.y)/2);
    dl->AddText(font, fs, at, 0xffffffff, (char *)letter, (char *)letter+n);
}
