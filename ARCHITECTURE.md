# How BENCtagger is put together

```
src/core/   no raylib, no window
  tg_file      UTF-8 paths, temporary files, replacing a file in one step
  tg_image     any picture -> RGBA -> JPEG or PNG
  tg_tags      reading and writing tags (TagLib)
  tg_convert   sound from one kind of file into another (libav)
src/gui/
  main         the window
  tg_gui       theme and widgets, from BENCsnip
  tg_glyphs    text in any script
  tg_filedlg   the system's own file dialogs
```

The core's compile line has no raylib on it, so it cannot grow a dependency on
one. That is what lets `make test` run without a display.

## Two libraries for one job

TagLib edits a tag where it sits. ffmpeg can only change one by writing the
whole file again, and drops what it does not recognise. So libav decodes,
encodes and says what a file is, and only TagLib writes tags - including onto
files libav has just made.

## Saving

`saveTags` copies the file beside itself, edits the copy, reads it back, and
renames it over the original. It is given the tags as they were and as they
should be, and writes the difference; a field nobody touched is not rewritten,
however oddly it was stored.

Track totals are the one place formats disagree: "3/12" in ID3, MP4 and APE, a
TRACKTOTAL of its own in Vorbis comments. WMA has one artist, so several are
joined there.

## Lyrics

ID3 holds lyrics once per language, and TagLib's property map turns two of those
into something no player reads. So for ID3 they bypass the map and are written
frame by frame. Elsewhere they are LYRICS, or whatever other name the file
already had them under. Only plain lyrics are read; ID3's separate frame for
timed ones (SYLT) is left alone.

## Pictures

A HEIC from a phone is a grid of tiles and a rotation. ffmpeg's "best stream" is
one tile, so `decodeTiles` puts them together. The rotation of a grid is only
exposed from libavformat 61.9; with ffmpeg 7.1 those pictures come out on their
side, which is why the static build uses 8.

A JPEG with an EXIF orientation is re-encoded upright, because players show the
pixels and ignore the instruction.

## Folders, later

Nothing in the core holds state. A track is a path and a `Tags`; `readTrack`,
`saveTags` and `convert` can be called in a loop, or from several threads on
different files. Folder mode is then:

* read every file, and show a field's value where they agree and "(various)"
  where they do not;
* title and track number stay per file, in a list;
* save by building each file's `after` from its own `before` plus only the
  fields that were edited. `saveTags` already writes only differences, so a
  "(various)" nobody touched needs no special case.

The window keeps one `Tags`; that is the part that has to become a vector.

## The icon

`assets/icon/benctagger.png` is the artwork. `make icons` trims its margin and
makes every size for Windows and Linux. macOS wants the margin, so the bundle
uses `benctagger.icns` as delivered.
