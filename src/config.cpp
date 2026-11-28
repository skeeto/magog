// Data folder: where magog keeps its credentials and cache, and the only
// place it writes so far
// This is free and unencumbered software released into the public domain.

// Write a file under the data directory, which is the only place magog
// ever writes in this version.
static b32 savefile(App *app, Arena scratch, Str path, Str data)
{
    assert(startswith(path, app->datadir) && path.len>app->datadir.len &&
           path[app->datadir.len]=='/');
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

// The cache file of one download, named after its manualUrl: what
// resolving it found (".json"), or its checksum XML (".xml").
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
