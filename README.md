<p align="center">
  <img src="assets/brand/BENCO_Logo_README.png" alt="BENCO Holdings" width="420">
</p>

# BENCtagger

[![build](https://github.com/bropple/BENCtagger/actions/workflows/ci.yml/badge.svg)](https://github.com/bropple/BENCtagger/actions/workflows/ci.yml)
[![license: MIT](https://img.shields.io/badge/license-MIT-78b946)](LICENSE)

Fill in what a song is called, who made it and what the cover looks like. Drop a
song on the window, or a folder of them, drop a picture on it, type, save.

![the BENCtagger window](docs/gui.png)

It takes whatever audio and whatever picture you have. A WebP or a HEIC off a
phone becomes a JPEG on the way in, because that is what players read.

## Getting it

The [latest release](https://github.com/bropple/BENCtagger/releases/latest) has
a Windows installer, a portable Windows zip, a disk image for Apple silicon Macs
and a Linux x86_64 archive. None of them need anything else installed.

The apps are not signed, so the first launch takes an extra step:

* **Windows**: at "Windows protected your PC", choose **More info**, then **Run
  anyway**.
* **macOS**: open it once and dismiss the warning, then go to **System Settings >
  Privacy & Security** and choose **Open Anyway**.

## Using it

```
make
./benctagger                      # or: ./benctagger song.mp3 cover.webp
                                  # or: ./benctagger folder/
```

* **Tab** goes to the next field, **Ctrl+S** saves, **Ctrl+Z** undoes. A label
  turns amber when its field differs from the file.
* Several artists, composers or genres go in one field with semicolons between.
* Click the cover to crop it: drag to move, scroll or **+** and **-** to zoom,
  **Enter** to keep. Until you save, the whole picture is still there to crop
  again.
* **LYRICS**, or **Ctrl+L**, has the words, with line breaks. Paste them in or
  type; timed ones (`[00:12.00] ...`) are kept as typed.
* **AS IS** writes the tags into the file you opened. The sound is not
  re-encoded; it is the same bytes afterwards.
* **MP3, M4A, OGG, OPUS, FLAC, WAV** make a new file beside it, tags included.
  If the sound is already in that codec it is copied over rather than encoded
  again.
* A file that cannot hold tags - AC-3, a Sun .au - opens anyway, set to convert.

## A whole folder

![a folder open in BENCtagger](docs/folder.png)

**FOLDER**, or drop one on the window, or drop several songs. They are listed on
the left, all of them selected, and what you type goes on the selected ones.

* Where the songs differ a field says **various**, and stays that way unless you
  type in it.
* Titles, track numbers and lyrics belong to one song: click it in the list.
  **Enter** goes to the same field of the next song, and so does **Ctrl+Down**.
* An album with two genres: select the songs of one with **Shift** or **Ctrl**,
  type it, then the others.
* **1 2 3** numbers the selected songs in the order they are listed.
* **SAVE** writes every song that changed. Converting makes new files of the
  selected ones, in a folder named after the format.
* Folders inside the folder are left alone, apart from **CD1**, **Disc 2** and
  the like.

## What it is careful about

* The original is replaced in one step, and only after the new copy has been
  read back. If anything goes wrong, the file you had is the file you have.
* Only what you changed is written. Ratings, replay gain, back covers, lyrics in
  a second language and tags nobody has heard of stay where they were.
* If a format cannot hold something as typed, it says which field.
* MP3s get ID3v2.3, which everything reads, unless they already had 2.4.

## Formats

| | tags in place | convert from | convert to |
|---|---|---|---|
| MP3, M4A/MP4, FLAC, Ogg, Opus, WAV | yes | yes | yes |
| AAC, AIFF, WMA, WavPack, APE, Musepack, TTA, DSF, Matroska | yes | yes | |
| anything else ffmpeg decodes | | yes | |

Pictures: JPEG, PNG, WebP, HEIC, AVIF, GIF, BMP, TIFF, TGA, JPEG 2000, SVG.
JPEG XL when ffmpeg was built with it. JPEG and PNG up to 3000 pixels are
embedded untouched; larger is scaled to that.

## Building

Needs a C++17 compiler, [raylib](https://www.raylib.com/) 5.5, ffmpeg 7.1 or
later and [TagLib](https://taglib.org/) 2.0 or later. raylib is looked for in
`vendor/raylib`, then `RAYLIB=/prefix`, then pkg-config.

```
pacman -S ffmpeg taglib           # or: brew install ffmpeg taglib raylib
make && make testmedia && make test
```

For a binary that needs nothing installed, `tools/build-deps.sh` builds static
ffmpeg and TagLib into `vendor/deps`, and `make` prefers them. `make info` says
what was found.

If you build raylib yourself for Windows, run `tools/no-gamepads.sh` on its
source first; without it the window can take ten seconds to open.

## Licence

MIT. The libraries have their own terms; see [NOTICE](NOTICE).
