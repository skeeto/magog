# Magog

Magog keeps a folder of [GOG](https://www.gog.com/) offline installers
up to date. It is a package manager for your DRM-free library: one
window shows which games have new installers and what's missing, then
downloads them in parallel, checked against GOG's MD5s. It runs on
Windows, macOS and Linux.

![Magog's Updates view](docs/screenshot.png)

* **Updates and Missing.** It compares your folder with your GOG
  library and lists reissued installers, new versions, and games or
  extras you don't have yet. Update all, or check what you want.
* **Your old installers stay.** A reissue with the same file name moves
  the old copy into `<game>/old/<date>/`, so the old set stays
  complete. Magog never replaces or deletes a file unless you ask.
* **Filters.** By platform, by language (extras included, read from
  their names), DLC, patches, extras, and MP3 or FLAC soundtracks.
* **Galaxy.** Downloads use GOG Galaxy's own partial-download format,
  and Magog can continue a download Galaxy started.
* **Read-only until you allow changes,** per folder, or per game.

## Building

You need CMake 3.25+ and a GCC or Clang toolchain (on Windows,
[w64devkit](https://github.com/skeeto/w64devkit) works). The first
configure downloads Dear ImGui and Wuffs.

    cmake -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build

That builds `Magog`, the window, which is also a command-line program:
`Magog help` lists its commands, such as `sync`, `scan`, `plan` and
`fetch`.

## Using it

Run Magog, sign in to GOG in your browser (Magog picks up the address
GOG lands on from the clipboard), and choose your installers folder.
Settings, the cache and your sign-in are kept in `%LOCALAPPDATA%\magog`
on Windows.

## License

Magog is free and unencumbered software released into the public
domain. See [UNLICENSE](UNLICENSE).
