// Theme tests: every text color reaches 4.5:1, and every indicator 3:1,
// against the backgrounds it is drawn on, in both palettes, by WCAG 2's
// contrast ratio. A failure names the pair and its ratio.

static Str ratiostr(Arena *a, f64 r)
{
    Buf b(a, 32);
    printfloat(&b, r, 2);
    return finish(&b);
}

// Takes the arena by address: its callers build what in the same arena.
static void checkpair(Test *t, Arena *perm, Str what, u32 fg, u32 bg, f64 min)
{
    Arena a = *perm;
    f64 r = contrast(fg, bg);
    t->run++;
    if (r < min) {
        t->failed++;
        fprintf(stderr, "FAIL: theme ");
        printstr(stderr, what);
        fprintf(stderr, ": ");
        printstr(stderr, ratiostr(&a, r));
        fprintf(stderr, ", below %.1f\n", min);
    }
}

static void test_theme(Test *t)
{
    Arena a = t->perm;
    expect(t, "theme.contrast.max", ratiostr(&a, contrast(rgb(0xffffff), rgb(0))), "21");
    expect(t, "theme.contrast.same", ratiostr(&a, contrast(rgb(0x777777), rgb(0x777777))), "1");
    // A known pair: #767676 on white is 4.54
    expect(t, "theme.contrast.grey", ratiostr(&a, contrast(rgb(0x767676), rgb(0xffffff))), "4.54");
    expect(t, "theme.packed", istr(&a, rgb(0x123456)), istr(&a, 0xff563412));

    Palette const *pals[] = {&lightpal, &darkpal};
    for (i32 p = 0; p < 2; p++) {
        Palette const *c = pals[p];
        Str name = p ? Str("dark ") : Str("light ");
        u32 grounds[] = {c->panel, c->stripe, c->selrow, c->hover, c->xfer};
        Str gnames[]  = {"panel", "stripe", "selrow", "hover", "xfer"};
        for (i32 g = 0; g < countof(grounds); g++) {
            Str on = concat(&a, name, concat(&a, " on ", gnames[g]));
            checkpair(t, &a, concat(&a, "text", on), c->text, grounds[g], 4.5);
            checkpair(t, &a, concat(&a, "dim", on), c->dim, grounds[g], 4.5);
            checkpair(t, &a, concat(&a, "accent", on), c->accent, grounds[g], 3);
            checkpair(t, &a, concat(&a, "checkborder", on), c->checkborder, grounds[g], 3);
        }
        checkpair(t, &a, concat(&a, name, "text on frame"), c->text, c->frame, 4.5);
        checkpair(t, &a, concat(&a, name, "text on button"), c->text, c->btn, 4.5);
        checkpair(t, &a, concat(&a, name, "text on button hover"), c->text, c->btnhover, 4.5);
        u32 prim[] = {c->primary, c->primaryhover, c->primarypress};
        for (i32 i = 0; i < countof(prim); i++) {
            checkpair(t, &a, concat(&a, name, "primary text"), c->primarytext, prim[i], 4.5);
        }
        for (i32 i = 0; i < TONE_COUNT; i++) {
            Str tone = concat(&a, name, concat(&a, "tone ", istr(&a, i)));
            checkpair(t, &a, concat(&a, tone, " on its pill"), c->tone[i], c->pill[i], 4.5);
            checkpair(t, &a, concat(&a, tone, " on panel"), c->tone[i], c->panel, 4.5);
            checkpair(t, &a, concat(&a, tone, " on stripe"), c->tone[i], c->stripe, 4.5);
        }
        checkpair(t, &a, concat(&a, name, "bar fill on track"), c->barfill, c->bartrack, 3);
        checkpair(t, &a, concat(&a, name, "bar paused on track"), c->barpaused, c->bartrack, 3);
        checkpair(t, &a, concat(&a, name, "bar label on fill"), c->barlabelfill, c->barfill, 4.5);
        checkpair(t, &a, concat(&a, name, "bar label on paused"), c->barlabelfill, c->barpaused, 3);
        checkpair(t, &a, concat(&a, name, "bar label on track"), c->barlabeltrack, c->bartrack, 4.5);
    }
    for (i32 i = 0; i < countof(icontints); i++) {
        checkpair(t, &a, concat(&a, "white on icon tint ", istr(&a, i)), rgb(0xffffff), icontints[i], 4.5);
    }

    expect(t, "theme.parse", istr(&a, parsetheme("dark")), istr(&a, THEME_DARK));
    expect(t, "theme.parse.bad", istr(&a, parsetheme("blue")), istr(&a, THEME_SYSTEM));
    expect(t, "theme.system.dark", istr(&a, themepalette(THEME_SYSTEM, 1)->dark), "1");
    expect(t, "theme.light.forced", istr(&a, themepalette(THEME_LIGHT, 1)->dark), "0");
}
