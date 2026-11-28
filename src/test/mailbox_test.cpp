// Mailboxes (one thread: the fake runs threads to completion)

static Str rendermail(Arena *a, Mail m)
{
    Buf b(a);
    if (m.overflow) {
        print(&b, "overflow ");
    }
    for (Record r = mailnext(&m); r.ok; r = mailnext(&m)) {
        print(&b, (i64)r.type);
        putbyte(&b, ':');
        print(&b, (i64)r.id);
        putbyte(&b, '=');
        print(&b, r.data);
        putbyte(&b, ' ');
    }
    return finish(&b);
}

static void test_mailbox(Test *t)
{
    Arena    a = t->perm;
    Mailbox *m = newmailbox(&a, 64, 0, 0);
    expect(t, "mail max", istr(&a, mailmax(m)), "48");
    expect(t, "mail idle", istr(&a, mailwait(m, 0)), "0");

    mailpost(m, 1, 10, "hello", 0);
    expect(t, "mail woke", istr(&a, mailwait(m, 0)), "1");
    mailpost(m, 2, 11, "", 0);
    expect(t, "mail once", istr(&a, mailwait(m, 0)), "0");
    expect(t, "mail take", rendermail(&a, mailtake(m)), "1:10=hello 2:11= ");
    expect(t, "mail empty", rendermail(&a, mailtake(m)), "");

    // 64 bytes: two records of 16+8, then no room for a third, which is
    // dropped along with every later non-blocking one until a take
    expect(t, "mail fill 1", istr(&a, mailpost(m, 1, 1, "aaaaaaaa", 0)), "1");
    expect(t, "mail fill 2", istr(&a, mailpost(m, 1, 2, "bbbbbbbb", 0)), "1");
    expect(t, "mail drop", istr(&a, mailpost(m, 1, 3, "cccccccc", 0)), "0");
    expect(t, "mail drop after", istr(&a, mailpost(m, 1, 4, "", 0)), "0");
    expect(t, "mail overflow", rendermail(&a, mailtake(m)), "overflow 1:1=aaaaaaaa 1:2=bbbbbbbb ");

    // Too large for any buffer: dropped, and the consumer learns of it
    mailwait(m, 0);
    Str big = {allocbytes(&a, 49), 49};
    expect(t, "mail too big", istr(&a, mailpost(m, 1, 5, big, 1)), "0");
    expect(t, "mail too big wakes", istr(&a, mailwait(m, 0)), "1");
    expect(t, "mail too big flag", rendermail(&a, mailtake(m)), "overflow ");

    // A blocking post that fits doesn't wait
    expect(t, "mail block", istr(&a, mailpost(m, 3, 6, "x", 1)), "1");
    expect(t, "mail block take", rendermail(&a, mailtake(m)), "3:6=x ");
}
