// Data folder: where magog keeps its credentials and cache, and the only
// place it writes so far
// This is free and unencumbered software released into the public domain.

// Whether path names something strictly inside the data directory:
// below it, with no empty, ".", or ".." components and no backslash or
// colon that could lead elsewhere.
static b32 indatadir(App *app, Str path)
{
    Str dir = app->datadir;
    if (!dir.len || path.len<=dir.len+1 || !startswith(path, dir) || path[dir.len]!='/') {
        return 0;
    }
    for (Str rest = cuthead(path, dir.len+1); rest.len;) {
        Cut c = cut(rest, '/');
        if (!c.head.len || c.head=="." || c.head==".." ||
                cut(c.head, '\\').ok || cut(c.head, ':').ok) {
            return 0;
        }
        if (c.ok && !c.tail.len) {
            return 0;  // trailing slash
        }
        rest = c.tail;
    }
    return 1;
}

// Write a file under the data directory, which is the only place magog
// ever writes in this version. Refuses, at run time, any other path.
static b32 savefile(App *app, Arena scratch, Str path, Str data)
{
    if (!indatadir(app, path)) {
        print(app->err, "magog: refusing to write outside the data folder: ");
        print(app->err, path);
        putbyte(app->err, '\n');
        return 0;
    }
    Str dir = path;
    for (; dir.len && dir[dir.len-1]!='/'; dir.len--) {}
    os_mkdirs(app->os, scratch, cuttail(dir, 1));
    return os_write(app->os, scratch, path, data);
}

static Str tokenpath(App *app, Arena *a)
{
    return concat(a, app->datadir, "/token.json");
}

// The cache file of a GOG API response, named after its URL.
static Str cachepath(App *app, Arena *a, Str url)
{
    Str name = cuthead(url, (iz)sizeof("https://")-1);
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/cache/");
    for (iz i = 0; i < name.len; i++) {
        u8 c = name[i];
        putbyte(&b, alnum(c) || c=='.' || c=='-' || c=='_' ? c : '_');
    }
    print(&b, ".json");
    return finish(&b);
}

// A checksum XML, kept by the MD5 of its file (32 hex digits).
static Str xmlpath(App *app, Arena *a, Str md5)
{
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/cache/xml/");
    print(&b, md5);
    print(&b, ".xml");
    return finish(&b);
}

// The cache file of one download, named after its manualUrl: what
// resolving it found (".json"). Earlier versions also kept its checksum
// XML there (".xml"), now kept by MD5 (xmlpath).
static Str filecache(App *app, Arena *a, Str url, Str ext)
{
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/cache/files/");
    for (iz i = 0; i < url.len; i++) {
        u8 c = url[i];
        putbyte(&b, alnum(c) || c=='.' || c=='-' || c=='_' ? c : '_');
    }
    print(&b, ext);
    return finish(&b);
}
