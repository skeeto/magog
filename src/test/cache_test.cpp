// Opt in: MAGOG_CACHE=DIR magog_test rebuilds a real cache folder (DIR,
// as magog keeps it) through fake routes made from it, syncing into an
// empty data folder, and compares what the sync wrote with the original.
// It prints only counts and the names of files that differ.
#include <dirent.h>

static Str slurp(Arena *a, Str path)
{
    Arena t = *a;
    char *z = (char *)alloc<u8>(&t, path.len+1);
    copybytes(z, path.data, path.len);
    FILE *f = fopen(z, "rb");
    if (!f) {
        return {};
    }
    fseek(f, 0, SEEK_END);
    iz len = (iz)ftell(f);
    fseek(f, 0, SEEK_SET);
    Str r = {};
    r.data = allocbytes(a, len);
    r.len  = (iz)fread(r.data, 1, (uz)len, f);
    fclose(f);
    if (!r.data) r.data = (u8 *)a->beg;
    return r;
}

// The names in a real directory, or none.
static Slice<Str> listreal(Arena *a, Str dir)
{
    Slice<Str> r = {};
    Arena t = *a;
    char *z = (char *)alloc<u8>(&t, dir.len+1);
    copybytes(z, dir.data, dir.len);
    DIR *d = opendir(z);
    if (!d) {
        return r;
    }
    for (struct dirent *e; (e = readdir(d));) {
        Str name = {(u8 *)e->d_name, (iz)__builtin_strlen(e->d_name)};
        if (name!="." && name!="..") {
            r = push(a, r, clone(a, name));
        }
    }
    closedir(d);
    return r;
}

struct CacheCount {
    i32 same;
    i32 differ;
    i32 missing;
};

static void cachecompare(Arena a, Os *os, CacheCount *c, Str want, Str gotpath, Str label)
{
    Str got = os_read(os, &a, gotpath, 1<<26);
    if (!got.data) {
        c->missing++;
    } else if (got == want) {
        c->same++;
        return;
    } else {
        c->differ++;
    }
    if (c->differ+c->missing <= 10) {
        fprintf(stderr, "realcache %s: ", got.data ? "differs" : "missing");
        printstr(stderr, label);
        fprintf(stderr, "\n");
    }
}

static void test_realcache(Test *t, Str dir)
{
    iz    cap = (iz)3 << 30;
    byte *mem = (byte *)malloc((uz)cap);
    if (!mem) {
        fprintf(stderr, "realcache: no memory\n");
        t->failed++;
        return;
    }
    Arena a = {mem, mem+cap};

    App *app = alloc<App>(&a);
    app->os       = newos(&a, (iz)3 << 29);
    app->os->regionmax = (iz)256 << 20;
    app->out      = newout(&a, app->os, 1);
    app->err      = newout(&a, app->os, 2);
    app->datadir  = os_datadir(app->os, &a);
    app->tokendir = app->datadir;
    appinit(app, &a);
    Os *os = app->os;
    vmkdir(os, "/data");
    vput(os, "/data/token.json", tokenjson(&a, "test", "r1", I64MAX/2));
    tokenadopt(app, testtoken("test", "r1", I64MAX/2));

    // Listing pages and details
    Str top   = dir;
    i32 nlist = 0, ndet = 0, nother = 0;
    Slice<Str> names = listreal(&a, top);
    Slice<Str> apiname = {};
    Slice<Str> apibody = {};
    for (iz i = 0; i < names.len; i++) {
        Str n   = names[i];
        Str url = {};
        Str lp  = "embed.gog.com_account_getFilteredProducts_mediaType_1_sortBy_title_page_";
        Str dp  = "embed.gog.com_account_gameDetails_";
        if (startswith(n, lp) && endswith(n, ".json")) {
            Int p = parseint(cuttail(cuthead(n, lp.len), 5));
            if (p.ok) url = listingurl(&a, p.val);
            nlist += url.len>0;
        } else if (startswith(n, dp) && endswith(n, ".json.json")) {
            Int id = parseint(cuttail(cuthead(n, dp.len), 10));
            if (id.ok) url = detailsurl(&a, id.val);
            ndet += url.len>0;
        }
        if (!url.len) {
            nother += n!="files" && n!="xml";
            continue;
        }
        Str body = slurp(&a, concat(&a, concat(&a, top, "/"), n));
        vroute(os, "GET", url, 200, body);
        apiname = push(&a, apiname, n);
        apibody = push(&a, apibody, body);
    }

    // Resolved records, each with a CDN URL of its own
    Str        fdir   = concat(&a, top, "/files");
    Slice<Str> fnames = listreal(&a, fdir);
    Slice<Str> recname = {};
    Slice<Str> recbody = {};
    Slice<Str> xmls    = {};
    Map<b32>  *recurls = 0;
    i32 noxml = 0;
    for (iz i = 0; i < fnames.len; i++) {
        Str n = fnames[i];
        if (!endswith(n, ".json")) continue;
        Str   src = slurp(&a, concat(&a, concat(&a, fdir, "/"), n));
        Json *j   = jsonparse(&a, src).root;
        Str   url = jsonstr(jsonget(j, "url"));
        Str   fn  = jsonstr(jsonget(j, "filename"));
        Str   md5 = jsonstr(jsonget(j, "md5"));
        i64   n64 = jsonint(jsonget(j, "bytes"), -1);
        recname = push(&a, recname, n);
        *upsert(&recurls, url, &a) = 1;
        recbody = push(&a, recbody, src);

        Buf c(&a);
        print(&c, "https://cdn.test/");
        print(&c, (i64)i);
        putbyte(&c, '/');
        print(&c, urlencode(&a, fn));
        Str     cdn = finish(&c);
        VRoute *r   = vroute(os, "GET", concat(&a, "https://embed.gog.com", url), 302, "");
        r->location = cdn;
        if (md5.len) {
            Str xml = slurp(&a, concat(&a, concat(&a, fdir, "/"), concat(&a, cuttail(n, 5), ".xml")));
            if (!xml.data) {
                xml = slurp(&a, concat(&a, concat(&a, top, "/xml/"), concat(&a, md5, ".xml")));
            }
            if (xml.data) {
                vroute(os, "GET", concat(&a, cdn, ".xml"), 200, xml);
                xmls = push(&a, xmls, xml);
            } else {
                noxml++;
            }
        } else if (n64 >= 0) {
            Buf h(&a);
            print(&h, "Content-Length: ");
            print(&h, n64);
            print(&h, "\r\n");
            VRoute *hr = vroute(os, "HEAD", cdn, 200, "");
            hr->headers = finish(&h);
        }
    }
    VRoute *icons = vroute(os, "GET", "https://api.gog.com/products?ids=", 200, "[]");
    icons->prefix = 1;
    fprintf(stderr, "realcache: %d listing pages, %d details, %d records, %d checksum XMLs, "
            "%d records missing their XML, %d other files\n",
            nlist, ndet, (i32)recname.len, (i32)xmls.len, noxml, nother);

    i32 status = -1;
    Str out    = runsync(app, &a, &status);
    i32 lines  = 0;
    for (iz i = 0; i < out.len; i++) lines += out[i]=='\n';
    Str last = {};
    i32 known = 0;  // failures of files the cache had a record of
    for (Str rest = out; rest.len;) {
        Cut c = cut(rest, '\n');
        if (c.head.len) last = c.head;
        rest = c.tail;
    }
    // Failures are expected for files the cache has no record of, such
    // as other languages of games flagged as updated, which a sync
    // resolves whatever the filter: only a few are shown
    i32 said = 0;
    for (Str rest = out; rest.len;) {
        Cut c = cut(rest, '\n');
        if (startswith(c.head, "magog: ")) {
            Str url = cut(cuthead(c.head, 7), ':').head;
            b32 had = upsert(&recurls, url, 0) != 0;
            known += had;
            if (had || ++said<=5) {
                fprintf(stderr, "realcache: sync said: ");
                printstr(stderr, c.head);
                fprintf(stderr, "\n");
            }
        }
        rest = c.tail;
    }
    fprintf(stderr, "realcache: sync status %d, %d lines, last: ", status, lines);
    printstr(stderr, last);
    fprintf(stderr, "\n");

    CacheCount api = {}, rec = {}, xc = {};
    for (iz i = 0; i < apiname.len; i++) {
        Str p = concat(&a, "/data/cache/", apiname[i]);
        cachecompare(a, os, &api, apibody[i], p, apiname[i]);
    }
    for (iz i = 0; i < recname.len; i++) {
        Str p = concat(&a, "/data/cache/files/", recname[i]);
        cachecompare(a, os, &rec, recbody[i], p, recname[i]);
    }
    for (iz i = 0; i < xmls.len; i++) {
        Checksum c = parsexml(&a, xmls[i]);
        Str      p = xmlpath(app, &a, c.md5);
        cachecompare(a, os, &xc, xmls[i], p, c.md5);
    }
    i32 extra = 0;
    for (VFile *f = os->files; f; f = f->next) {
        if (!f->node || !startswith(f->path, "/data/cache/")) continue;
        Str rel = cuthead(f->path, 12);
        b32 known = startswith(rel, "xml/");
        for (iz i = 0; !known && i < apiname.len; i++) known = rel == apiname[i];
        for (iz i = 0; !known && i < recname.len; i++) known = rel == concat(&a, "files/", recname[i]);
        if (!known) {
            extra++;
            fprintf(stderr, "realcache: new file ");
            printstr(stderr, rel);
            fprintf(stderr, "\n");
        }
    }
    fprintf(stderr, "realcache: API %d same, %d differ, %d missing; records %d same, %d differ, "
            "%d missing; XMLs %d same, %d differ, %d missing; %d new files\n",
            api.same, api.differ, api.missing, rec.same, rec.differ, rec.missing,
            xc.same, xc.differ, xc.missing, extra);
    expect(t, "realcache fails only what failed before", istr(&a, known), "0");
    expect(t, "realcache API", istr(&a, api.differ+api.missing), "0");
    expect(t, "realcache records", istr(&a, rec.differ+rec.missing), "0");
    expect(t, "realcache XMLs", istr(&a, xc.differ+xc.missing), "0");
    free(mem);
}
