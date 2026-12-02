// The login code from GOG's landing address: its two origins only, and
// no code longer than a job can carry.
static void test_logincode(Test *t)
{
    Arena a = t->perm;
    expect(t, "logincode.embed",
           logincode(&a, " https://embed.gog.com/on_login_success?origin=client&code=ab%2Bc \t"),
           "ab+c");
    expect(t, "logincode.www",
           logincode(&a, "https://www.gog.com/on_login_success?code=xyz"), "xyz");
    expect(t, "logincode.other",
           istr(&a, logincode(&a, "https://evil.example/on_login_success?code=x").len), "0");
    Buf b(&a, 2048);
    print(&b, "https://embed.gog.com/on_login_success?code=");
    for (i32 i = 0; i < 1025; i++) putbyte(&b, 'x');
    expect(t, "logincode.long", istr(&a, logincode(&a, finish(&b)).len), "0");
}

// Which URLs may carry the token
static void test_goghost(Test *t)
{
    Arena a = t->perm;

    static struct { Str url; b32 want; } cases[] = {
        {"https://embed.gog.com/account/getFilteredProducts", 1},
        {"https://embed.gog.com/downloads/x/en1installer0",   1},
        {"https://api.gog.com/products?ids=1",                1},
        {"https://embed.gog.com",                             0},
        {"http://embed.gog.com/x",                            0},
        {"https://gog.com/x",                                 0},
        {"https://www.gog.com/x",                             0},
        {"https://auth.gog.com/token",                        0},
        {"https://gog-cdn-fastly.gog.com/x",                  0},
        {"https://evil.example#.gog.com/x",                   0},
        {"https://evil.example/.gog.com/x",                   0},
        {"https://embed.gog.com@evil.example/x",              0},
        {"https://embed.gog.com:443@evil.example/x",          0},
        {"https://embed.gog.com.evil.example/x",              0},
        {"https://EMBED.GOG.COM/x",                           0},
        {"https://xembed.gog.com/x",                          0},
        {"",                                                  0},
    };
    for (iz i = 0; i < countof(cases); i++) {
        Str name = concat(&a, "goghost ", cases[i].url);
        expect(t, name, istr(&a, goghost(cases[i].url)), istr(&a, cases[i].want));
    }

    // The token goes to embed but never to the CDN
    App *app = newapp(&a);
    app->token.access = "secret";
    app->token.expires = I64MAX;
    vroute(app->os, "GET", "https://embed.gog.com/x", 200, "{}");
    HttpResp r = gogget(app, &a, "https://embed.gog.com/x", 1<<10, 0);
    expect(t, "gogget status", istr(&a, r.status), "200");
    expect(t, "gogget header", app->os->lastreq, "Authorization: Bearer secret\r\n");
    r = gogget(app, &a, "https://gog-cdn.gog.com/x", 1<<10, 0);
    expect(t, "gogget refused", istr(&a, r.err.data!=0), "1");
    expect(t, "gogget requests", istr(&a, app->os->requests), "1");

    // Untrusted numbers are bounded before any arithmetic
    expect(t, "retry-after huge", istr(&a, retryafter("9223372036854775807", 0)),
           istr(&a, 86400*1000));
    expect(t, "retry-after date", istr(&a, retryafter("Thu, 01 Jan 1970 00:00:10 GMT", 0)),
           "10000");
    expect(t, "http date year", istr(&a, parsehttpdate("Thu, 01 Jan 99999999999 00:00:00 GMT")), "-1");
    expect(t, "http date hour", istr(&a, parsehttpdate("Thu, 01 Jan 2020 -1:00:00 GMT")), "-1");
    Token tk = parsetoken(&a, "{\"expires_in\":9223372036854775807}", 1000);
    expect(t, "token expires huge", istr(&a, tk.expires), istr(&a, 1000 + (i64)366*86400*1000));
}
