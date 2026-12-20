# Magog : downloader for GOG offline installers

Magog keeps a folder of [GOG][] offline installers up to date: a package
manager for your DRM-free library. It is a small, native application that
lists missing or updated installers, downloads them to a Galaxy-compatible
folder layout, and checks them against GOG's hashes. It runs on Windows,
macOS and Linux.

![screenshot](docs/screenshot.png)

* **Updates and Missing.** It compares your folder with your GOG library
  and lists reissued installers, new versions, and games or extras you
  don't have yet. Update all, or check what you want.
* **Your old installers stay.** A reissue with the same file name moves
  the old copy into `<game>/old/<date>/`, so the old set stays complete.
  Magog never replaces or deletes a file unless you ask.
* **Filters.** By platform, by language (extras included, read from their
  names), DLC, patches, extras, and MP3 or FLAC soundtracks.
* **Galaxy.** Downloads use GOG Galaxy's own partial-download format, and
  Magog can continue a download Galaxy started.

## Building

Requires CMake 3.25+ and a GCC or Clang toolchain.

* Windows: [w64devkit][] recommended
* macOS: Xcode command line tools
* Linux: needs X11 and Wayland development packages

The first configure downloads Dear ImGui and Wuffs, and on macOS and Linux
also SDL3, mbedTLS and cpp-httplib.

    $ cmake -B build -DCMAKE_BUILD_TYPE=MinSizeRel
    $ cmake --build build

That builds the combination GUI and command-line program. Windows:
`Magog.exe`; macOS `magog` and `Magog.app`; Linux: `magog`. `magog help`
lists its commands, such as `sync`, `scan`, `plan` and `fetch`.

Install a desktop entry and icon on Linux:

    $ cmake --install build --prefix ~/.local

## Using it

Run Magog, click to sign in to GOG in your browser, copy the location bar
which Magog picks up automatically, then choose your installers folder.
Under Wayland, Magog picks up the address when focus returns to its
window. Magog remembers each folder you choose, with its own filter, and
Settings switches between them: for instance a folder of Linux
installers on one disk and Windows installers on another. Settings,
cache, and session token are kept in:

* Windows: `%LOCALAPPDATA%\magog`
* macOS: `~/Library/Application Support/magog`
* Linux: `$XDG_DATA_HOME/magog` (`~/.local/share/magog`).

## License

Magog is free and unencumbered software released into the public domain.
See [UNLICENSE](UNLICENSE).


[GOG]: https://www.gog.com/
[w64devkit]: https://github.com/skeeto/w64devkit
