# Architecture

## Files

| File | Holds |
|---|---|
| `palette.blood` | `State`, `Msg`, the list layout and the pure `update` function |
| `results.blood` | What matches a query, in which order |
| `view.blood` | Drawing the palette |
| `menus.blood` | The rows of the menus macOS draws |
| `settings.blood` | The settings window's state, update function and what each page holds |
| `main.blood`, `settings_window.blood` | The two windows and the event loop |
| `actions.blood` | Carrying out actions, the clipboard, the shortcut |
| `sources.blood` | Commands and snippets, and what the system has to open |
| `sources_mac.blood`, `sources_linux.blood` | Apps, settings panes and system actions of each |
| `windows.blood` | Where each window command puts a window, and the list of open windows |
| `system.blood`, `system_linux.blood` | Volume, media keys and all apps at once; what does the rest on each Linux desktop |
| `platform.blood` | Which system this is, and the words that differ |
| `clips.blood` | Clipboard history |
| `placeholders.blood` | What `{date}` and the like stand for, and filling them in |
| `asking.blood` | The questions that a snippet, link or command asks before it is used |
| `bookmarks.blood` | Reading the bookmark files of web browsers, Firefox's packed ones too |
| `processes.blood` | What runs, grouped by app, with what each takes, and stopping it |
| `recast.blood` | Paste As: other letters, lines, JSON, encodings and colours |
| `made.blood` | What is made up on request: passwords, identifiers, random numbers, dice and coins |
| `printed.blood` | What a command prints, line by line |
| `look.blood` | Files and screenshots: what is asked for, what came back, the grid |
| `emoji.blood`, `emoji_data.blood` | Emoji and symbols: the grid, the search, skin tones, and the list that `scripts/fetch-emoji.py` writes |
| `menusearch.blood`, `native/mac/menusearch.m` | The menus of the app in front: reading them, finding an item, choosing it |
| `updates.blood` | Asking GitHub for the latest version, and telling of a newer one |
| `bindings.blood` | Aliases, and global shortcuts for what the search finds |
| `raycast.blood` | Importing Raycast's snippets and quicklinks: reading, what becomes of each, the preview |
| `undo.blood` | Writing an import, and undoing it |
| `rest.blood` | Starting anew without a window once hidden for a minute, to give memory back |
| `habits.blood` | Learned ranking and favorites |
| `files.blood` | Reading and writing the user's own folder without ever losing a file |
| `prefs.blood` | `settings.txt` and hotkey parsing |
| `search.blood` | Fuzzy matching |
| `units.blood` | Units, and which part of the calculator answers a query |
| `calc.blood`, `tips.blood`, `bases.blood` | Arithmetic; percentages, tips and bills; hex, binary and the like |
| `dates.blood`, `zones.blood`, `zone_rules.blood` | Days and times; time zones; their rules, which `scripts/make-zones.py` writes |
| `currency.blood` | Currencies: reading a question, getting the rates once a day, keeping them |
| `words.blood` | Reading a question word by word, for these |
| `native.blood`, `native/mac/bloodcast_mac.m` | Glass, menus, right clicks, opening, running commands, pasting, clipboard marks, login item, screen lock, the request to GitHub |
| `native/mac/windows.m`, `native/mac/system.m` | Windows of other apps, through Accessibility; volume, media keys, hiding and quitting |
| `native/linux/windows.c` and its `_x11`, `_ipc`, `_kwin` | The same on X11, on Sway, i3 and Hyprland, and on KDE |
| `native/mac/files_mac.m` | Spotlight, the text in screenshots, copied images, thumbnails, Quick Look |
| `native/mac/emoji.m` | Drawing emoji, and which ones this macOS has |
| `native/mac/settings_mac.m` | The settings window, in AppKit |
| `art.blood` | Which icons a frame needs, and keeping them ready |
| `timers.blood` | Timers: reading a question, their rows, ringing, handing them over |
| `selfcheck.blood` | The live self-check |

`native.blood` lists everything Bloodcast asks of the system. `native/mac` answers it on a Mac; Linux gets the same
list in `native/linux`, which is being written. Shared code never says "Mac": where words differ it uses `s.os.pick`.

`update` has no side effects. It records what should happen in `State`, and the loop in `main.blood`
has it done. That is what makes nearly everything testable without a window.

The window is layered, bottom to top: panel `NSGlassEffectView`, dark scrim, the Metal view with the
rows, one `NSGlassEffectView` for each control and the open menu, then Blood's overlay Metal view with
their labels. That order lets rows slide under real glass.

The selection follows the pointer, so no row has a hover colour. What acts on a row sits on that row, and
everything around the controls swallows clicks, so that a near miss opens nothing.

Colour alphas in `view.blood` look tiny because Blood blends in linear light. Judge them on screen, not
by their numbers.

## Releasing

Raise `version` in `package.blood`, add that version to `CHANGELOG.md`, and start
`.github/workflows/release.yml` on `main`. It tests, builds and runs the app, records which commit the zip
came from, and drafts a release. Nothing is public until you publish the draft. The
[Homebrew tap](https://github.com/ChloeVPin/homebrew-tap) follows within about an hour.

Now and then, run `scripts/make-zones.py` on a system with current time zone data: countries change their rules.

Actions are pinned to commits, and Blood to a checksum in `scripts/get-blood.sh`.

## Icons

Interface icons come from [iconmcp.com](https://iconmcp.com) and are bundled in `native/icons.inc`. To
use another one, add its name to `scripts/fetch-icons.py` and run it. `folder`, `image`, `book` and `smile` are our own.

`native/mac/bloodcast_mac.m` draws every icon at its exact pixel size, and `art.blood` uploads it as an
image. Keep icons on whole points: on a 1x display anything else blurs. Don't use Blood's `v.icon`; it
scales app icons from 64 pixels in one rough step.

The app icon is `assets/Bloodcast.icon`, an Icon Composer document. After changing it, run
`scripts/make-icon.sh`, which needs [Macbuild](https://github.com/ChloeVPin/Macbuild) but not an installed
Xcode. The results are kept in `assets`, so building the app needs neither.
