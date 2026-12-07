# What magog knows about GOG

Notes from probing the live API (2026-11), and from Galaxy's files on
disk. Unofficial: GOG documents none of this.

## Sign-in

Only Galaxy's client credentials work, and its `redirect_uri` must be
`https://embed.gog.com/on_login_success?origin=client`, so a localhost
callback is impossible. magog opens the auth URL in the browser and
watches the clipboard for the address of the page GOG lands on, taking
`code` from it. `GET auth.gog.com/token` exchanges it (with the same
`redirect_uri`) for an access token (1 hour) and a refresh token.

## Listings

- `embed.gog.com/account/getFilteredProducts?mediaType=1&sortBy=title&page=N`:
  100 per page, `totalPages`. Each has `id`, `slug`, `title`, `image`
  (protocol-relative base URL for icons), `worksOn`, `updates`, and
  `dlcCount`, and `url`, the store page's path. That path is often not
  `/en/game/<slug>` (164 of 515 games): `wing_commander`'s is
  `/en/game/wing_commander_35th_anniversary_edition`, several games
  share one bundle's page, and a few have none (empty). DLCs are not
  listed separately. The top level has
  `updatedProductsCount`, GOG's own "updated" badge count.
- `embed.gog.com/account/gameDetails/ID.json`: `downloads` as
  `[[language, {os: [file...]}]]`, where each file has `manualUrl`,
  `name`, `version`, `size` (rounded, e.g. "4 GB"). Also `extras` and
  `dlcs`, which nest the same shape. DLC files belong in the base
  game's folder. Languages are display names ("English", "Deutsch").
- `api.gog.com/products/ID?expand=downloads`: the same files with ids
  and language codes, but sizes still rounded to MiB.

### Hidden products (checked 2026-11-28)

- The listing reports `hasHiddenProducts: true`, yet no product in it
  has `isHidden` set, and `&hiddenFlag=1` (with any `mediaType`) gives
  0 products and `hasHiddenProducts: false` with the bearer token on
  embed.gog.com. `hidden=1`, `showHidden=1` and `isHidden=1` change
  nothing.
- `embed.gog.com/user/data/games` lists every owned id: 626 against the
  listing's 513. Of the 113 not listed, `api.gog.com/products?ids=`
  calls 79 packs and 24 DLCs, and 10 are gone (404). The gameDetails
  of those 10 have no downloads, extras or DLCs.
- So nothing downloadable is missing from the plain listing, which
  magog keeps using. A product the listing marks `isHidden` gets the
  "Hidden on GOG" chip.

### Languages

Lure of the Temptress lists `en2installer0` and `de2installer0` with
matching names and versions in gameDetails, but they are different
files: different CDN names (`..._enUS_...pkg`, `..._deDE_...pkg`),
sizes and MD5s. The same holds for its Windows and Linux installers.
Entries in different languages are not merged.

### The updates flag

The listing cached on 2026-11-27 flagged 273 products (`updates` 1,
`updatedProductsCount` 273). A sync then fetched every gameDetails,
and the live listing on 2026-11-28 flagged none. So fetching a game's
details very likely clears GOG's flag, along with the "updated" badges
on the website, and a flag can be seen only once.

magog therefore keeps its own marks in `cache/pending.json`:
`{"marks":{"ID":{"seen":MS,"cleared":MS}}}`, where `seen` is the time
of the listing page that flagged the game. A game is marked while
`seen > cleared`. Each sync saves the marks before fetching any
details, and clears a mark only when that game's details were fetched
fresh and all its records refreshed without error. A marked game's
files are all resolved again, even if cached, and whatever the
filter: the flag is about the whole game. A mark that is cleared and no
longer flagged is dropped.

The flag is only a hint: each sync also re-resolves the oldest
thirtieth of the resolved records (by record time), so every record
is refreshed about once a month of daily syncs.

### New DLC (checked 2026-11-29)

A DLC bought or given later shows in its game's gameDetails `dlcs`,
but nothing in the listing changes: `dlcCount` is 0 for every product
and the game's `updates` flag stays 0. Tropico 4's Complete DLC Pack
was missing this way: its game's cached details, kept a day, were from
before it.

`embed.gog.com/user/data/games` gives every owned product id
(`{"owned":[...]}`, DLCs included: 637 ids against 515 listed games),
and `api.gog.com/v2/games/ID` names the games a DLC requires in
`_links.requiresGames[].href` (`.../v2/games/1435068351?locale=en-US`).
A sync fetches the owned ids alongside the listing, looks up each id
that is new since `cache/owned.json` and not a listed game, and
refetches the details of the listed games it requires. An id counts as
known (saved in `owned.json`) once its lookup answered and those
details were fetched fresh. The first such sync looks up every DLC.
Ten owned DLCs are gone from the catalog (404 from v2/games), which
settles them.

### Icons

`api.gog.com/products?ids=A,B,...` (up to 50 ids, no token) gives
`images.icon` (or `sidebarIcon2x`), protocol-relative. A sync keeps
the URLs in `cache/icons.json` as `{"ID":"https://..."}`, refetches
them all once the file is older than the sync's maximum age, and
otherwise fetches only ids it lacks.

## Files

- `embed.gog.com` + `manualUrl` (with the bearer token) redirects once
  (302) to a signed CDN URL whose last component is the file name.
- Installers: the CDN URL + `.xml` is the checksum file:
  `<file name= md5= chunks= timestamp= total_size=>` with one `<chunk
  from= to=>md5</chunk>` per 10 MiB. This is the only exact size.
- Extras have no checksum file (404). A `HEAD` of the CDN URL gives the
  exact `Content-Length`.
- GOG reissues files under the **same name** (e.g. Warcraft: Orcs and
  Humans, rebuilt 2024 under its 2019 name). A matching name is not a
  matching file. Compare the size, then the MD5. The XML `timestamp` is
  when the file was built.
- Version strings are not ordered (Tropico 4 went from 2.0.0.2 to
  1.06.345). "Current" means "listed now". Anything else in the folder
  is an older version.
- About 1.8 requests per file. 3,217 files resolve in about 3 minutes
  with 8 workers.

### Ranged requests (checked 2026-11-28, `magog probe`)

Probed on one extra (`deus_ex_avatar.zip`, 23,728 bytes) served by
`gog-cdn-fastly.gog.com`:

- `Range: bytes=0-99` gives 206 with exactly `Content-Range: bytes
  0-99/23728` and `Content-Length: 100`, plus `Accept-Ranges: bytes`.
- Validators: a strong `ETag` and a `Last-Modified`. The ETag, 32 hex
  digits, is the file's MD5: it matched a local copy. So an extra
  without a checksum XML still has an MD5 to check against.
- **`If-Range` is ignored.** A stale ETag in `If-Range` still gets 206
  with the range, where HTTP says it should get 200 and the whole file.
  A resumed download can't rely on it to notice a reissue. magog must
  compare each response's ETag (or Last-Modified) and the total in
  `Content-Range` with what it saved, and restart when either changed.
- A range past the end gives 416.

## Galaxy's download folder

- Folder per game, named after the slug. Some older folders use other
  names (`homm3`, `barony_cursed_edition`), so matching folders by the
  file names inside them is needed too.
- Partial downloads: `<slug>/!Temp/<slug>/<file>.download`, allocated
  at full size, beside `<file>.state`. Each part is renamed into
  `!Temp/<slug>/<file>` as it finishes, and its `.state` removed. A
  `.download` without a `.state` was never started (Tropico 4's `-2.bin`:
  full size, zeros wherever sampled).
- `.state`: a version byte (2), a u32 chunk count, then a record per
  10 MiB chunk: its state (0 not started, 1 in progress, 2 done), a u32
  sub-chunk count, and a byte per sub-chunk. Galaxy writes one sub-chunk,
  flagged 0 when not started and 1 otherwise, so every record is
  `00 01 00 00 00 00`, `01 01 00 00 00 01` or `02 01 00 00 00 01`. The
  chunks match the checksum XML's, so they can be checked and resumed by
  MD5. An in-progress chunk holds part of its data.
- Galaxy fetches chunks out of order and several at once. A partial of
  80 Days paused on 2026-11-28 had chunks 0 and 2 done, 1, 3 and 6 in
  progress, the rest not started and still zero. All three in-progress
  chunks already matched their MD5s, so "in progress" may mean "written
  but not yet confirmed".
- On finishing a set (Tropico 4, 2026-11-28), Galaxy renamed each part
  into the game folder (same file ID, so a rename, not a copy), deleted
  the `.state` files and `!Temp/<slug>`, and left the empty `!Temp`.

## Galaxy and magog (experiments, 2026-11-28, Galaxy 2.1.13.83)

Run on F:/gog with Into the Breach, Fantasy General and Fates of Ort,
each a single-file installer under a new name. Galaxy's own downloads of
offline installers are "ExtrasDownload" jobs.

- **Pausing.** A pause drops the chunks in flight: none were left in
  progress, and only done chunks held data. The UI's percentage counts
  data in flight, so it jumps and overstates what is kept (13% shown, 2
  of 21 chunks done).
- **Who holds a paused partial.** Only GalaxyClient.exe, and only the
  `.state`; nothing holds the `.download`. A lock check can't see Galaxy,
  so the process check (GalaxyClient, GalaxyClientService,
  GalaxyCommunication) is the right gate.
- **Quitting.** Galaxy logs "Pause state changed to unpaused" as it
  quits, so a paused job resumes by itself at the next start. Once,
  GalaxyClient.exe stayed alive, idle and windowless, for minutes after
  its log ended; it had to be ended in Task Manager.
- **After "Continue in magog".** Galaxy's job stays queued. At the next
  start it begins again from zero (a new `.download`), ignoring the file
  magog placed, and on finishing replaces that file with its own copy
  (same bytes). So after taking over a partial, the job must be
  cancelled in Galaxy.
- **Cancelling.** No options are offered. Galaxy renames the `.download`
  to `<file>.download` plus 8 random letters, deletes it, and deletes
  `!Temp/<slug>` recursively. Files in the game folder are untouched,
  including one magog placed.
- **Finishing.** Galaxy moves the file into the game folder replacing a
  file of the same name (the file ID changes), then deletes `!Temp/<slug>`
  recursively. A same-name reissue downloaded in Galaxy therefore destroys
  the old installer, and anything else in `!Temp/<slug>` goes with it.
- **A partial magog started.** Starting the same file in Galaxy reused
  magog's `.download` and `.state` in place (same file IDs): it began at
  50% with magog's 15 of 30 chunks, finished the rest, and placed it,
  keeping the file ID. So "Let Galaxy finish it" works for magog's
  partials too.
- **Opening a game's page** ran a CloudSavesBackup job, which made
  `<folder>/!Cloud Sync Backup/...` and deleted it again when empty.

## Installers and uninstallers (experiments, 2026-12-03)

Run with Ultima II's offline installer (Inno Setup 5.6.1, GOG's 2018
script, 12 MB, `ultima_2`, id 1207662603) into `%TEMP%\magog-p0`, the
way magog will run them: started suspended in a job object without
kill-on-close, working directory `%TEMP%`, after
`AllowSetForegroundWindow(ASFW_ANY)`. Command line:

    setup.exe /SP- /SILENT /SUPPRESSMSGBOXES /NORESTART /NOCLOSEAPPLICATIONS /DIR="…" /LANG=english /LOG="…"
    unins000.exe /SILENT /SUPPRESSMSGBOXES /NORESTART /LOG="…"

- **Elevation stays in the job.** The stub (asInvoker) runs its `.tmp`,
  which starts an elevated copy of the stub after UAC, which runs an
  elevated `.tmp`. All of them, and everything they start (GOG's
  `scriptinterpreter.exe`, `icacls`, GalaxyClient.exe), were in the job.
  Only WerFault was outside it. Job ActiveProcesses reaching 0 is a
  sound "done".
- **The exit code comes through.** The outer stub exits with the
  elevated `.tmp`'s code.
- **Declining UAC** exits with code 2 ("cancelled") after about 1.7 s,
  with no message box, and nothing is written.
- **No wizard pages.** `/SILENT` skipped the welcome, EULA and folder
  pages: only the progress window showed, and it came to the front.
  `/LANG=english` was accepted. Nothing started at the end.
- **Setup crashes at the very end, every time.** After "Installation
  process succeeded" it notifies Galaxy, then the elevated `.tmp` dies
  with an access violation (0xC0000005, reported as 0xC000041D), and
  every stub exits with 0xC000041D (-1073740771). The same happened
  without a job object, so it isn't magog's doing. The install itself is
  complete and registered; only the crashed setup's `is-*.tmp` folder
  in `%TEMP%` is left behind. So the exit code can't decide success:
  the registration must.
- **Shortcuts.** It made a desktop shortcut for all users
  (`C:\Users\Public\Desktop`), a Start menu folder for all users with
  Documents and Tools subfolders, and a "Launch …" shortcut in the
  install folder. The uninstaller removes them.
- **Galaxy is told.** When Galaxy is installed, setup runs
  `GalaxyClient.exe /gameId=<id> /command=installed /path="<dir>"`
  elevated. It de-elevates through GalaxyClientService and exits -31;
  the de-elevated copy adds the game to Galaxy's database as an
  "offline product", installation state offlineUnplayable, even with
  Galaxy not running. The uninstaller sends `uninstallStart` and then
  `uninstallComplete`, and Galaxy deletes the product again. A magog
  install therefore writes to Galaxy's database by way of GOG's own
  installer, and an uninstall undoes it.
- **`/DIR` wins over the previous folder.** Installing again into
  another folder made a second full copy and moved the registration
  (`path`, `InstallLocation`) to it. The first copy was orphaned: its
  files stayed, unregistered. Installing again into the registered
  folder works in place.
- **The uninstaller hands off and the job waits.** `unins000.exe`
  starts an elevated copy of itself, which runs `%TEMP%\_iu<random>.tmp`.
  Both stubs exit (code 0) about 1.5 s before the `_iu` copy finishes,
  and Galaxy's second notice comes later still. The job covered all of
  it. The `_iu*.tmp` file stays in `%TEMP%`.
- **The uninstaller asks about saves, even with `/SUPPRESSMSGBOXES`.**
  GOG's script shows its own box: "Do you want to keep all saved
  games? (Selecting "No" will also delete the game installation
  folder)". It waits for an answer.
  - **No** deletes the whole folder, including files the installer
    never shipped (a stand-in save in the root and one in
    `__support\save` both went).
  - **Yes** removes the registration, the shortcuts and most game files,
    but leaves the folder with every file the installer didn't ship,
    the save files it did ship (a changed `PLAYER` among them), and
    whole subfolders (`DOSBOX`, `__redist`, `__support`).
- **The registry.** Setup wrote the `GOG.com\Games\<id>` key (32-bit
  view) with `ver` equal to the installer's version (`1.0 GOG v2`),
  `installer_language` `english`, `lang_code` `en-US`, `exe`,
  `workingDir` and `launchParam`, plus the `<id>_is1` uninstall key.
  Uninstalling removed both.
- **Older installers' versions.** GOG lists some older installers by
  build alone, such as Avernum's `(gog-4)`. Those register the version
  in their file name instead (`setup_avernum_2.1.0.4.exe` writes `VER`
  `2.1.0.4` and `BUILD` `4`), so magog accepts either as the installed
  version.
- **Files outside the folder.** GOG's support files go to
  `C:\ProgramData\GOG.com\supportInstaller` (an older `uninstall.dll`
  than the one there was skipped), and the uninstaller removed
  `supportInstaller\<id>`.
- **`goggame-galaxyFileList.ini` isn't only Galaxy's** (Empire Earth
  Gold, Master of Orion, Inno 5.6.1). Some offline installers write one
  as they start, listing only the folders their uninstaller keeps
  (`dirs_counter`, `D0=…\Saved Games`). Galaxy's own lists start each
  section with `files_counter` and a line per file. When Galaxy updated
  Master of Orion after magog installed it, it rewrote the registration
  (`ver`, `INSTALLDATE`) and wrote its file list over the offline one.
  The registry tells installers apart too: offline installers write
  `osbit` and `buildId`, Galaxy writes `BUILDID` and no `osbit`, but a
  Galaxy update keeps the offline values, so magog goes by the file list.
