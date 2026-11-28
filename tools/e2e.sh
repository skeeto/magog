#!/bin/sh
# e2e.sh: magog's end-to-end tests against real GOG, in %TEMP% only
#
# $ tools/e2e.sh [TEST...]        # default: the phase 5 tests
#
# Every test gets a fresh library and data folder under
# $TEMP/magog-e2e/run-<time>/<test>, the data folder starting as a copy
# of the real cache so a run fetches only what it tests. The token is
# shared through --tokendir. Real library folders are only ever read
# (to compare MD5s and copy test material); nothing here writes outside
# the run folder except token.json, which magog itself may refresh.
#
# Environment: MAGOG (default build/magog.exe), GOGLIB (default F:/gog,
# read only), KEEP=1 keeps the run folder.
#
# This is free and unencumbered software released into the public domain.

set -u
export MSYS_NO_PATHCONV=1   # manualUrls aren't paths
MAGOG=${MAGOG:-build/magog.exe}
GOGLIB=${GOGLIB:-F:/gog}
# Empty TEMP or LOCALAPPDATA would put the run at the drive's root
[ -n "$TEMP" ] && [ -n "$LOCALAPPDATA" ] || { echo "e2e: TEMP and LOCALAPPDATA must be set" >&2; exit 2; }
TMPW=$(cygpath -m "$TEMP")
[ -n "$TMPW" ] || exit 2
TOKEN=$(cygpath -m "$LOCALAPPDATA")/magog
RUN=$TMPW/magog-e2e/run-$(date +%Y%m%d-%H%M%S)
PASS=0
FAIL=0
FAILED=

case "$RUN" in
"$TMPW"/*) ;;
*) echo "e2e: refusing a run folder outside $TMPW" >&2; exit 2 ;;
esac
[ -x "$MAGOG" ] || { echo "e2e: no $MAGOG" >&2; exit 2; }
[ -f "$TOKEN/token.json" ] || { echo "e2e: not signed in ($TOKEN)" >&2; exit 2; }
[ -d "$TOKEN/cache" ] || { echo "e2e: no cache in $TOKEN" >&2; exit 2; }
mkdir -p "$RUN"

# The manualUrls and files the tests use
AVATAR=/downloads/deus_ex/13553            # deus_ex_avatar.zip, no XML
AVATARMD5=e51c87aba477e0a7565732e9fe1e642c
SECRET=/downloads/ultima_worlds_of_adventure_2_martian_dreams/99892
PKGS="/downloads/children_of_morta_paws_and_claws/en2installer0
/downloads/master_of_orion_elerian_fiefdoms/en2installer0
/downloads/master_of_orion_gnolam_league/en2installer0
/downloads/master_of_orion_trilarian_shoal/en2installer0"
DOOM=/downloads/doom_ii_master_levels_game/en1installer0
DOOMFILE='setup_doom_ii_with_master_levels_1.9_(28044).exe'
KYR=/downloads/legend_of_kyrandia/en1installer0
KYRFILE='setup_legend_of_kyrandia_1.1_(20270).exe'
ENH=doom_ii_enhanced
ENHEXE='setup_doom_ii_enhanced_january_23_update_(64bit)_(60827).exe'
ENHBIN='setup_doom_ii_enhanced_january_23_update_(64bit)_(60827)-1.bin'


# Helpers

say()  { printf '%s\n' "$*"; }
ok()   { PASS=$((PASS+1)); say "  pass: $*"; }
bad()  {
    FAIL=$((FAIL+1))
    case " $FAILED " in *" $CUR "*) ;; *) FAILED="$FAILED $CUR" ;; esac
    say "  FAIL: $*"
}
check() { # check DESCRIPTION COMMAND...
    d=$1; shift
    if "$@"; then ok "$d"; else bad "$d"; fi
}

# Start a test: a fresh library (allowed) and data folder.
begin() {
    CUR=$1
    W=$RUN/$1
    D=$W/data
    L=$W/lib
    OUT=$W/out
    mkdir -p "$D" "$L" "$OUT"
    cp -r "$TOKEN/cache" "$D/cache"
    say "==> test $1: $2"
}

allow() { m allow --yes >"$OUT/allow" 2>&1 || bad "allow: $(cat "$OUT/allow")"; }

# Run magog on this test's folders, output to $OUT/<name>, status in RC.
m() { "$MAGOG" "$@" --datadir "$D" --tokendir "$TOKEN" --root "$L"; }
run() { # run NAME ARGS...
    _name=$1; shift
    m "$@" >"$OUT/$_name" 2>&1
    RC=$?
    sed 's/^/    | /' "$OUT/$_name"
}
frun() { # frun FAULTS NAME ARGS...: with a fault plan
    _faults=$1; shift
    MAGOG_FAULTS=$_faults run "$@"
}

md5()     { md5sum "$1" | cut -d' ' -f1; }
has()     { grep -q -- "$2" "$OUT/$1"; }
fetched() { sed -n 's/.*, fetched \([0-9]*\) of [0-9]* chunks.*/\1/p' "$OUT/$1" | tail -n1; }
leftover() { find "$L" -path '*/!Temp/*' -type f | grep -q .; }
nofiles()  { ! leftover; }

# Done chunks in a .state (Galaxy's format: version, count, records)
statedone() {
    python -I -c '
import sys
b = open(sys.argv[1], "rb").read()
n = int.from_bytes(b[1:5], "little"); i = 5; done = 0
for _ in range(n):
    st, k = b[i], int.from_bytes(b[i+1:i+5], "little")
    done += st == 2; i += 5 + k
print(done)' "$1"
}

flipbyte() { # flipbyte FILE OFFSET
    python -I -c '
import sys
with open(sys.argv[1], "r+b") as f:
    f.seek(int(sys.argv[2])); c = f.read(1); f.seek(int(sys.argv[2]))
    f.write(bytes([c[0] ^ 0xff]))' "$1" "$2"
}

# Run the queue until it's done (after an exit fault, say).
finish() { # finish NAME
    run "$1" queue resume
}


# The tests

t1() {
    begin 1 "an extra without an XML"
    allow
    run fetch fetch "$AVATAR"
    check "fetch succeeds" [ $RC = 0 ]
    f=$L/deus_ex/deus_ex_avatar.zip
    check "the file is in place" [ -f "$f" ]
    check "its MD5 is GOG's ($AVATARMD5)" [ "$(md5 "$f")" = $AVATARMD5 ]
    if [ -f "$GOGLIB/deus_ex/deus_ex_avatar.zip" ]; then
        check "it matches the copy in $GOGLIB" \
              [ "$(md5 "$f")" = "$(md5 "$GOGLIB/deus_ex/deus_ex_avatar.zip")" ]
    fi
    check "nothing is left in !Temp" nofiles
    run again fetch "$AVATAR"
    check "fetching it again does nothing" has again "0 files"
}

t2() {
    begin 2 "a recased name"
    allow
    run fetch fetch "$SECRET"
    check "fetch succeeds" [ $RC = 0 ]
    f=$(find "$L" -iname secret_answers.zip | head -n1)
    check "the file is in place" [ -n "$f" ]
    [ -n "$f" ] && mv "$f" "$(dirname "$f")/SECRET_ANSWERS.ZIP"
    run plan plan "$SECRET"
    check "the recased file counts as current" has plan "==> 0 items"
}

t3() {
    begin "${T3ID:-3}" "four one-chunk macOS DLC installers in parallel"
    allow
    before=$(stat -c %Y "$TOKEN/token.json")
    # shellcheck disable=SC2086
    frun "${T3FAULTS:-}" fetch fetch $PKGS -j 4
    check "fetch succeeds" [ $RC = 0 ]
    check "four files placed" [ "$(grep -c '^ok  ' "$OUT/fetch")" = 4 ]
    check "one in children_of_morta" \
          [ "$(ls "$L"/children_of_morta*/*.pkg 2>/dev/null | wc -l)" = 1 ]
    check "three in master_of_orion" \
          [ "$(ls "$L"/master_of_orion*/*.pkg 2>/dev/null | wc -l)" = 3 ]
    check "nothing is left in !Temp" nofiles
    T3BEFORE=$before
}

t4() {
    begin 4 "a short last chunk"
    allow
    run fetch fetch "$DOOM"
    check "fetch succeeds" [ $RC = 0 ]
    check "all 3 chunks fetched" [ "$(fetched fetch)" = 3 ]
    run verify verify "$DOOMFILE"
    check "verify: it matches GOG's" has verify "matches GOG's"
}

t5() {
    begin 5 "six chunks"
    allow
    run fetch fetch "$KYR"
    check "fetch succeeds" [ $RC = 0 ]
    f=$(find "$L" -name "$KYRFILE" | head -n1)
    check "the file is in place" [ -n "$f" ]
    g=$(find "$GOGLIB" -maxdepth 2 -name "$KYRFILE" 2>/dev/null | head -n1)
    if [ -n "$g" ] && [ -n "$f" ]; then
        check "it matches the copy in $GOGLIB" [ "$(md5 "$f")" = "$(md5 "$g")" ]
    fi
    KYRCOPY=$f
}

t6() {
    begin 6 "kill and resume"
    allow
    # Slow enough that the first chunk reaches the .state before the
    # exit, and the second lands unrecorded: reopening finds it by MD5
    frun "exit@chunk:2,rate=1500000" fetch fetch "$DOOM"
    check "the exit fault ends it" [ $RC = 3 ]
    st=$(find "$L" -name '*.state' | head -n1)
    done=0
    [ -n "$st" ] && done=$(statedone "$st")
    say "    .state says $done of 3 chunks done, 2 landed"
    check "the .state was flushed" [ "$done" -gt 0 ]
    finish resume
    check "resume succeeds" [ $RC = 0 ]
    check "only the chunk that never landed fetched" [ "$(fetched resume)" = 1 ]
    run verify verify "$DOOMFILE"
    check "verify: it matches GOG's" has verify "matches GOG's"
    check "nothing is left in !Temp" nofiles

    for n in 1 2 3 4; do
        rm -rf "$L"/* "$D/queue.json" "$D/items"
        frun "exit@step:$n" step$n fetch "$AVATAR"
        if [ $RC = 0 ]; then
            say "    (the plan has fewer than $n steps)"
            break
        fi
        check "exit at step $n" [ $RC = 3 ]
        finish step${n}r
        check "step $n: resume succeeds" [ $RC = 0 ]
        check "step $n: the file is GOG's" \
              [ "$(md5 "$L/deus_ex/deus_ex_avatar.zip" 2>/dev/null)" = $AVATARMD5 ]
        check "step $n: nothing is left in !Temp" nofiles
    done
}

t7() {
    begin 7 "a finished chunk flipped after an unclean exit"
    allow
    frun "exit@chunk:3,rate=3000000" fetch fetch "$KYR"
    check "the exit fault ends it" [ $RC = 3 ]
    st=$(find "$L" -name '*.state' | head -n1)
    dl=$(find "$L" -name '*.download' | head -n1)
    done=0
    [ -n "$st" ] && done=$(statedone "$st")
    say "    .state says $done of 6 chunks done, 3 landed"
    check "chunk 1 is marked done" [ "$done" -gt 0 ]
    [ -n "$dl" ] && flipbyte "$dl" 1000
    finish resume
    check "resume succeeds" [ $RC = 0 ]
    check "the 3 that never landed and the flipped one fetched" \
          [ "$(fetched resume)" = 4 ]
    run verify verify "$KYRFILE"
    check "verify: it matches GOG's" has verify "matches GOG's"
}

t8() {
    begin 8 "injected errors"
    allow
    frun "403@cdn:1" e403 fetch "$AVATAR"
    check "403: resolved again and done" [ $RC = 0 ]
    rm -rf "$L"/* "$D/queue.json" "$D/items"
    frun "503@cdn:1" e503 fetch "$AVATAR"
    check "503: retried and done" [ $RC = 0 ]
    rm -rf "$L"/* "$D/queue.json" "$D/items"
    t0=$(date +%s)
    frun "429@cdn:1" e429 fetch "$AVATAR"
    t1=$(date +%s)
    check "429: held, then done" [ $RC = 0 ]
    check "429: held about a minute ($((t1-t0)) s)" [ $((t1-t0)) -ge 50 ]
    check "the file is GOG's" \
          [ "$(md5 "$L/deus_ex/deus_ex_avatar.zip" 2>/dev/null)" = $AVATARMD5 ]
}

t11() {
    begin 11 "a single-file reissue"
    if [ -z "${KYRCOPY:-}" ] || [ ! -f "$KYRCOPY" ]; then
        bad "needs test 5's Kyrandia"
        return
    fi
    dir=$L/$(basename "$(dirname "$KYRCOPY")")
    mkdir -p "$dir"
    cp "$KYRCOPY" "$dir/"
    flipbyte "$dir/$KYRFILE" 12345678
    touch -d 2019-05-01 "$dir/$KYRFILE"
    flipped=$(md5 "$dir/$KYRFILE")
    cp -r "$RUN/5/data/cache/xml" "$D/cache/"   # test 5 kept its XML
    allow
    run verify verify "$KYRFILE"
    check "verify: one corrupt chunk" has verify "corrupt: 1 of 6 chunks"
    run fetch fetch "$KYRFILE"
    check "fetch succeeds" [ $RC = 0 ]
    old=$(find "$dir/old" -name "$KYRFILE" 2>/dev/null | head -n1)
    check "the flipped copy is in old/<date>/" [ -n "$old" ]
    check "old/ is dated from the file (2019-05-01)" \
          [ "$(basename "$(dirname "$old")")" = 2019-05-01 ]
    check "the old copy is intact" [ "$(md5 "$old" 2>/dev/null)" = "$flipped" ]
    run verify2 verify "$KYRFILE"
    check "the new copy matches GOG's" has verify2 "matches GOG's"

    # A fault at every step, on a small file (a reissue by size)
    for n in 1 2 3 4 5 6; do
        rm -rf "$L"/* "$D/queue.json" "$D/items"
        mkdir -p "$L/deus_ex"
        printf 'not the avatar' >"$L/deus_ex/deus_ex_avatar.zip"
        touch -d 2020-01-02 "$L/deus_ex/deus_ex_avatar.zip"
        frun "exit@step:$n" step$n fetch "$AVATAR"
        last=$RC
        if [ $RC = 0 ]; then
            say "    (the plan has fewer than $n steps)"
        else
            check "exit at step $n" [ $RC = 3 ]
            finish step${n}r
            check "step $n: resume succeeds" [ $RC = 0 ]
        fi
        check "step $n: the file is GOG's" \
              [ "$(md5 "$L/deus_ex/deus_ex_avatar.zip" 2>/dev/null)" = $AVATARMD5 ]
        check "step $n: the old one is in old/2020-01-02/" \
              [ "$(cat "$L/deus_ex/old/2020-01-02/deus_ex_avatar.zip" 2>/dev/null)" = 'not the avatar' ]
        check "step $n: nothing is left in !Temp" nofiles
        [ $last = 0 ] && break
    done
}

t11b() {
    begin 11b "a multi-part reissue"
    src=$GOGLIB/$ENH
    if [ ! -f "$src/$ENHBIN" ]; then
        bad "no $src to copy"
        return
    fi
    mkdir -p "$W/pristine"
    cp "$src/$ENHEXE" "$src/$ENHBIN" "$W/pristine/"   # read only
    flipbyte "$W/pristine/$ENHEXE" 4096
    touch -d 2024-01-23 "$W/pristine/$ENHEXE" "$W/pristine/$ENHBIN"

    setup() {
        rm -rf "$L"/* "$D/queue.json" "$D/items"
        mkdir -p "$L/$ENH"
        cp -p "$W/pristine/$ENHEXE" "$L/$ENH/"
        ln "$W/pristine/$ENHBIN" "$L/$ENH/$ENHBIN"
    }
    linked() { # linked DATE: old/<date>/ holds the flipped exe and a link
        o=$L/$ENH/old/$1
        [ "$(md5 "$o/$ENHEXE" 2>/dev/null)" = "$(md5 "$W/pristine/$ENHEXE")" ] &&
        [ "$(stat -c %i "$o/$ENHBIN" 2>/dev/null)" = "$(stat -c %i "$W/pristine/$ENHBIN")" ] &&
        [ "$(stat -c %h "$W/pristine/$ENHBIN")" = 3 ]
    }

    setup
    allow
    run verify verify "$ENHEXE" "$ENHBIN"
    check "verify: the exe differs" has verify "differs  "
    check "verify: -1.bin matches GOG's" has verify "matches GOG's"
    run fetch fetch "$ENHEXE"
    check "fetch succeeds" [ $RC = 0 ]
    check "-1.bin was checked and kept" has fetch "unchanged: kept"
    check "old/2024-01-23/ holds the old exe and -1.bin as a link" linked 2024-01-23
    run verify2 verify "$ENHEXE"
    check "the new exe matches GOG's" has verify2 "matches GOG's"

    for n in 1 2 3 4 5 6 7 8 9 10 11 12; do
        setup
        rm -f "$D/verify.log"
        run verify$n verify "$ENHEXE"
        frun "exit@step:$n" step$n fetch "$ENHEXE"
        last=$RC
        if [ $RC != 0 ]; then
            check "exit at step $n" [ $RC = 3 ]
            finish step${n}r
            check "step $n: resume succeeds" [ $RC = 0 ]
        else
            say "    (the plan has fewer than $n steps)"
        fi
        check "step $n: old/ holds the old exe and the link" linked 2024-01-23
        check "step $n: nothing is left in !Temp" nofiles
        [ $last = 0 ] && break
    done
}

t12() {
    begin 12 "old by name"
    mkdir -p "$L/xcom_ufo_defense"
    f=$L/xcom_ufo_defense/setup_xcom_ufo_defense_1.0.0.1.exe
    printf 'an older installer' >"$f"
    sum=$(md5 "$f")
    allow
    m scan -v "$L" >"$OUT/scan" 2>&1   # long: lists every game
    grep 'setup_xcom_ufo_defense_1.0.0.1' "$OUT/scan" | sed 's/^/    | /'
    check "the scan calls it old" has scan "old  *setup_xcom_ufo_defense_1.0.0.1.exe"
    run plan plan xcom_ufo_defense
    check "the plan doesn't move it" sh -c "! grep -q '1.0.0.1.exe.*old/' '$OUT/plan'"
    check "it is left in place, unchanged" [ "$(md5 "$f")" = "$sum" ]
}

t13() {
    begin 13 "refusals: the path budget"
    allow
    frun "maxpath=60" plan plan "$AVATAR"
    check "the planner refuses (status 1)" [ $RC = 1 ]
    check "it says why" has plan "would pass 60 characters"
    frun "maxpath=60" fetch fetch "$AVATAR"
    check "fetch places nothing" [ ! -e "$L/deus_ex/deus_ex_avatar.zip" ]
}

t14() {
    begin 14 "instances and space"
    allow
    MAGOG_FAULTS=rate=1000000 m fetch "$DOOM" >"$OUT/first" 2>&1 &
    pid=$!
    sleep 5
    run second fetch "$AVATAR"
    check "a second instance is refused" [ $RC != 0 ]
    check "it says why" has second "running\|lock"
    wait $pid
    check "the first finishes" [ $? = 0 ]

    rm -rf "$L"/* "$D/queue.json" "$D/items"
    frun "diskfree=0" full fetch "$AVATAR"
    check "disk full: it stops" [ $RC != 0 ]
    check "disk full: it says so" has full "space"
    id=$(m queue 2>/dev/null | sed -n 's/^\([0-9]*\) .*/\1/p' | tail -n1)
    run retry queue retry "$id"
    check "retry is accepted" [ $RC = 0 ]
    finish resume
    check "then it's done" [ $RC = 0 ]
    check "the file is GOG's" \
          [ "$(md5 "$L/deus_ex/deus_ex_avatar.zip" 2>/dev/null)" = $AVATARMD5 ]
}

t15() {
    T3ID=15 T3FAULTS="expire@token:3" t3   # its own folder
    CUR=15
    say "==> test 15: a token refresh in the middle of a queue"
    after=$(stat -c %Y "$TOKEN/token.json")
    check "token.json was refreshed" [ "$after" != "$T3BEFORE" ]
}

# Signed URLs and the token never reach disk or logs.
privacy() {
    CUR=privacy
    say "==> no signed URLs or tokens in the data folders"
    hits=$(grep -rlE 'sig=|access_token|refresh_token|https://[^"]*\?' \
               --exclude-dir=cache "$RUN"/*/data 2>/dev/null)
    check "none found" [ -z "$hits" ]
}

tests=${*:-"1 2 3 4 5 6 7 8 11 11b 12 13 14 15"}
for t in $tests; do
    t$t
done
privacy
say "==> $PASS passed, $FAIL failed${FAILED:+ (tests:$FAILED)}"
say "    $RUN"
[ "${KEEP:-}" ] || [ $FAIL != 0 ] || rm -rf "$RUN"
[ $FAIL = 0 ]
