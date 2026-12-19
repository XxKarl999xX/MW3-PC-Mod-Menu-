# Privacy and packaging

## What this snapshot includes

- Menu and loader source/projects, vendored dependency source/licenses, address notes and existing test source.
- Documentation and 21 background images/animations in `assets/backgrounds/`, including `me.gif`.
- A separate portable package with freshly built Release Win32 binaries, backgrounds, instructions and dependency license notices.

## What was excluded

- All music and audio files, custom sounds, MIDI songs, piano recordings, sample libraries and SoundFonts.
- Saved looper projects and sound slots, which can embed recordings and instrument audio.
- Settings, profiles, gamertag, key bindings, startup selections, layouts, sequencer patterns, logs and other personal runtime state.
- Visual Studio user settings/cache, original build directories, debug symbols, object files and existing binaries.
- Game executables, reversing copies and generated artifacts/previews.
- Previous Git history, remotes and personal author identity.

The original working tree and personal media were not edited. Packaging used a source allowlist rather than recursively copying the working project.

## Checks and limits

The package report records the actual scan/build results. Checks cover common credential formats, email/IP patterns, private keys, local user paths, the local account name in owned files/binaries, image metadata and forbidden file types/folders. Third-party author names and public upstream URLs remain as required attribution. These checks reduce common disclosure risks; they do not prove the absence of every possible secret or identify every person depicted in an image.

Image metadata checks cover author/owner, comments/descriptions, GPS, EXIF, XMP and IPTC. The backgrounds are copied without visual changes. `me.gif` is included as the non-personal asset identified by the project owner.

Release binaries are rebuilt without compiler/linker debug information, then scanned as both byte strings and UTF-16 strings for private paths and account identifiers. The source archive omits `.git` entirely. The local repository has no commits or remotes; anyone publishing it should choose their own author identity and license before making a first commit.

## After running the menu

The menu writes files beside its DLL. Its logs can include selected file paths, device information, option changes and gamertags. Projects can embed complete samples and SoundFonts. Profiles can store custom text. The runtime folders and common media extensions are ignored by Git, but `.gitignore` does not stop someone from manually zipping a directory or forcing files into Git.

Share the prepared archives, or rebuild a fresh package using only the two Release binaries, approved backgrounds, documentation and license texts. Inspect new assets and metadata before adding them. Do not copy the whole used `bin/` or portable directory into a public upload.
