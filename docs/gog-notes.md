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
  `dlcCount`. DLCs are not listed separately. The top level has
  `updatedProductsCount`, GOG's own "updated" badge count.
- `embed.gog.com/account/gameDetails/ID.json`: `downloads` as
  `[[language, {os: [file...]}]]`, where each file has `manualUrl`,
  `name`, `version`, `size` (rounded, e.g. "4 GB"). Also `extras` and
  `dlcs`, which nest the same shape. DLC files belong in the base
  game's folder. Languages are display names ("English", "Deutsch").
- `api.gog.com/products/ID?expand=downloads`: the same files with ids
  and language codes, but sizes still rounded to MiB.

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

## Galaxy's download folder

- Folder per game, named after the slug. Some older folders use other
  names (`homm3`, `barony_cursed_edition`), so matching folders by the
  file names inside them is needed too.
- Partial downloads: `<slug>/!Temp/<slug>/<file>.download`, allocated
  at full size, beside `<file>.state`. Each part is renamed into
  `!Temp/<slug>/<file>` as it finishes. A part that had finished but was
  not yet renamed had no `.state`.
- `.state`: a tag byte (2), a u32 chunk count, then 6 bytes per 10 MiB
  chunk. The first byte is 0 (not started), 1 (in progress) or
  2 (done), followed by `01 00 00 00` and a flag byte (0 when not
  started, else 1). The chunks match the checksum XML's, so they can be
  checked and resumed by MD5.
