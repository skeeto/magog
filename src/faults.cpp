// Fault plan: injected failures for end-to-end tests (MAGOG_FAULTS)
//
// A comma-separated list of items, each either
//   ACTION@POINT[:N]  do ACTION at the Nth time the code passes POINT
//                     (counting from 1), or every time without :N
//   NAME=VALUE        a setting, such as diskfree=0
// for example "exit@chunk:2,403@cdn:1,diskfree=0". Which points and
// actions exist is up to the code that asks (faultat). The plan is
// honored only when both the library folder and the data folder are
// under the temporary folder, so it can never touch real data.
//
// This is free and unencumbered software released into the public domain.

struct Fault {
    Fault *next;
    Str    action;
    Str    point;
    i64    at;    // the hit to act on, from 1, or 0 for every hit
    i64    hits;  // atomic
    b32    isset; // a NAME=VALUE setting: point is NAME, action VALUE
};

struct Faults {
    Fault *list;
    Str    err;   // why the plan was refused, null if none
};

static Faults parsefaults(Arena *perm, Str spec)
{
    Faults  r    = {};
    Fault **tail = &r.list;
    for (Str s = spec; s.len;) {
        Cut item = cut(s, ',');
        s = item.tail;
        Str t = trim(item.head);
        if (!t.len) {
            continue;
        }
        Fault *f = alloc<Fault>(perm);
        Cut    kv = cut(t, '=');
        Cut    ap = cut(t, '@');
        if (kv.ok && !ap.ok) {
            f->isset  = 1;
            f->point  = trim(kv.head);
            f->action = trim(kv.tail);
            if (!f->point.len) {
                r.err = "a setting without a name";
                return r;
            }
        } else if (ap.ok && !kv.ok) {
            Cut pn = cut(ap.tail, ':');
            f->action = trim(ap.head);
            f->point  = trim(pn.head);
            if (pn.ok) {
                Int n = parseint(trim(pn.tail));
                if (!n.ok || n.val<1) {
                    r.err = "a count that isn't a positive number";
                    return r;
                }
                f->at = n.val;
            }
            if (!f->action.len || !f->point.len) {
                r.err = "an item without an action or a point";
                return r;
            }
        } else {
            r.err = "an item that is neither ACTION@POINT nor NAME=VALUE";
            return r;
        }
        *tail = f;
        tail  = &f->next;
    }
    return r;
}

// Pass a point: the action to take now, or null. Every trigger on the
// point counts the pass, from any thread.
static Str faultat(Faults *fs, Str point)
{
    Str r = {};
    for (Fault *f = fs ? fs->list : 0; f; f = f->next) {
        if (f->isset || f->point!=point) {
            continue;
        }
        i64 n = __atomic_add_fetch(&f->hits, 1, __ATOMIC_RELAXED);
        if (!r.data && (!f->at || f->at==n)) {
            r = f->action;
        }
    }
    return r;
}

// A setting's value, or null.
static Str faultvalue(Faults *fs, Str name)
{
    for (Fault *f = fs ? fs->list : 0; f; f = f->next) {
        if (f->isset && f->point==name) {
            return f->action;
        }
    }
    return {};
}

// The fault plan from MAGOG_FAULTS for a run on this library folder,
// or null if there is none or it may not be honored, which is reported.
static Faults *loadfaults(App *app, Arena *perm, Str libroot)
{
    Str spec = os_getenv(app->os, perm, "MAGOG_FAULTS");
    if (!spec.len) {
        return 0;
    }
    Str    tmp = os_tempdir(app->os, perm);
    Faults f   = parsefaults(perm, spec);
    if (!belowdir(libroot, tmp) || !belowdir(app->datadir, tmp)) {
        f.err = "the library and data folders must both be in the temporary folder";
    }
    if (f.err.data) {
        print(app->err, "magog: ignoring MAGOG_FAULTS: ");
        print(app->err, f.err);
        putbyte(app->err, '\n');
        return 0;
    }
    Faults *r = alloc<Faults>(perm);
    *r = f;
    return r;
}
