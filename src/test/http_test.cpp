// Whole responses over the streaming platform HTTP, and ranges

static Str renderresp(Arena *a, HttpResp r)
{
    Buf b(a);
    print(&b, (i64)r.status);
    if (r.err.data) {
        print(&b, " err: ");
        print(&b, r.err);
    }
    print(&b, " [");
    print(&b, r.body);
    print(&b, "] ");
    print(&b, header(r.headers, "Content-Range"));
    return finish(&b);
}

static void test_fetch(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    Str   url = "https://cdn.example/f.bin";
    VRoute *r = vroute(os, "GET", url, 200, "0123456789abcdef");
    r->ranges    = 1;
    r->validator = "\"abc\"";
    r->headers   = "ETag: \"abc\"\r\n";

    HttpReq req = {};
    req.method = "GET";
    req.url    = url;
    req.raw    = 1;
    for (iz piece = 0; piece < 5; piece++) {
        os->piece = piece;
        Str got = renderresp(&a, fetch(os, &a, req, 1<<10, 0));
        expect(t, concat(&a, "fetch piece ", istr(&a, piece)), got, "200 [0123456789abcdef] ");
    }
    os->piece = 3;
    expect(t, "fetch too big", renderresp(&a, fetch(os, &a, req, 10, 0)),
           "200 err: response too large [012345678] ");
    expect(t, "fetch exact", renderresp(&a, fetch(os, &a, req, 16, 0)),
           "200 [0123456789abcdef] ");

    req.headers = "Range: bytes=4-9\r\nIf-Range: \"abc\"\r\n";
    expect(t, "fetch range", renderresp(&a, fetch(os, &a, req, 1<<10, 0)),
           "206 [456789] bytes 4-9/16");
    req.headers = "Range: bytes=10-99\r\n";
    expect(t, "fetch range end", renderresp(&a, fetch(os, &a, req, 1<<10, 0)),
           "206 [abcdef] bytes 10-15/16");
    req.headers = "Range: bytes=4-9\r\nIf-Range: \"old\"\r\n";
    expect(t, "fetch if-range", renderresp(&a, fetch(os, &a, req, 1<<10, 0)),
           "200 [0123456789abcdef] ");

    req.headers = {};
    req.method  = "HEAD";
    vroute(os, "HEAD", url, 200, "")->headers = "Content-Length: 16\r\n";
    HttpResp h = fetch(os, &a, req, 1<<10, 0);
    expect(t, "fetch head", renderresp(&a, h), "200 [] ");
    expect(t, "fetch head body", istr(&a, !!h.body.data), "1");

    req.method = "GET";
    req.url    = "https://down.example/";
    vroute(os, "GET", req.url, 0, "")->err = "could not connect";
    HttpResp d = fetch(os, &a, req, 1<<10, 0);
    expect(t, "fetch down", renderresp(&a, d), "0 err: could not connect [] ");
    expect(t, "fetch down kind", istr(&a, d.kind), istr(&a, HTTP_ECONNECT));

    Cancel c = {};
    os_lockinit(&c.lock);
    os_cancel(os, &c);
    req.url = url;
    HttpResp x = fetch(os, &a, req, 1<<10, &c);
    expect(t, "fetch cancelled", istr(&a, x.kind), istr(&a, HTTP_ECANCEL));
}
