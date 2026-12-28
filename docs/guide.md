# Guide

## Keys

| Key | Does |
|---|---|
| Option+Space | Show or hide, from any app |
| Return | Open, run or paste the selected item |
| Cmd+Return | The next most useful thing: show an app in Finder, copy without pasting |
| Cmd+1 to Cmd+9 | Run that result |
| Cmd+K | What else you can do with the item. Type to pick a line of the menu |
| Cmd+F | Add to or remove from favorites, or pin a copy |
| Tab, Shift+Tab | Search, Clipboard History, Files, Screenshots, Snippets, Emoji & Symbols, or the rows of an open menu |
| Cmd+P | Narrow the clipboard history, the files or the emoji to one kind |
| Cmd+Y | Quick Look at a file or a screenshot |
| Esc | One step back: the menu, the text, the question, the view, then hide |
| Cmd+, | Settings |
| Cmd+R, Cmd+Q | Reload your files, or quit |

With a mouse, the highlight follows the pointer. Click to open. The button at the end of the row, or a right click, opens the same menu as Cmd+K.

## What you can type

- **An app name.** Favorites and what you use most come first. A dot marks what is running.
- **An alias.** A short name of your own, such as `dc` for Discord. It puts that result first.
- **A sum.** `1,000 x 3`, `100 + 10%`, `sqrt(81)`, `255 in hex`. Start with `=` when it could be something else, as in `=24/7`.
- **A conversion.** `500 km to mi`, `5'11" in cm`, `100 c to f`, `100 Mbps to MB/s`.
- **A currency.** `100 usd to eur`, `$20 + 15% in pounds`, once you turn it on in Settings, Search. The rates are for information: a bank or a card uses its own.
- **A date or a time.** `days until march 3`, `3 weeks from today`, `9am to 5:30pm`, `time in tokyo`, `3pm london in new york`.
- **A bill.** `20% tip on $45`, `$120 split 4 ways`, `15% off $80`.
- **Something made up.** `new password`, `password 32`, `pin 4`, `uuid`, `random 1-100`, `flip a coin`, `2d6`. Make Another in Cmd+K tries again.
- **A color.** `#c8152f`, `rgb(200, 21, 47)` or `hsl(351, 81%, 43%)`, written another way. Add `to hsl` for the one you want.
- **A timer.** `timer 10m`, `timer 25 min tea`, `10 minute timer`, `remind me in 20 minutes to call`. The time left stands on top of the search, where Return stops it. A sound and a message tell when it is up.
  A running timer keeps the computer from falling asleep by itself, and it ends when Bloodcast quits.
- **A window command,** such as `left half` or its initials, `lh`.
- **A system action or a settings pane.** Volume, media keys, Wi-Fi, lock, sleep, dark mode, Hide All Other Apps, Empty Trash, restart and more. The ones that could cost you work ask first. Pick Color copies a color from anywhere on the screen. Keep Awake keeps the computer and its display on until you choose Stop Keeping Awake or quit Bloodcast, or for 1 or 4 hours.
- **A file name,** from three letters on.
- **Anything else.** Search the web for it, in your browser, or look a word up in Dictionary.

## Settings

Press Cmd+, or click Settings. Changes apply at once.

<img src="settings.png" alt="The Clipboard page of the settings window" width="480">

## Aliases and shortcuts

In Settings, Shortcuts, find an app, a command, a view, a snippet, a settings pane or a system action. Then type an alias, or click Record and press the keys. To take a shortcut away, click it and press Delete.

A shortcut works from any app and does what Return does. A view opens in Bloodcast, and the same keys hide it again. Actions you can't undo still ask first. You can have 31 shortcuts besides the one for Bloodcast.

## Windows

These move the window you came from. Give the ones you use a shortcut in Settings, Shortcuts, and they work without opening Bloodcast.

- **Halves, thirds, fourths and quarters.** On an upright display, thirds and fourths lie on top of each other.
- **Maximize, Almost Maximize, Center, Make Larger, Make Smaller,** or only the full height or width.
- **Next Display and Previous Display.** A window that fills half of one display fills half of the other.
- **Restore** puts it back where it was before the first of these.
- **Toggle Full Screen and Minimize.**

Open Windows lists every window, minimized ones last. Type part of a title or an app, then press Return to go there.

macOS wants the same permission for this as for [pasting](#pasting-into-other-apps), and Bloodcast asks for it the first time. On Linux, your desktop decides what works, and Bloodcast leaves out the rest. GNOME on Wayland lets no app move the windows of others.

## Menu bar

The bolt in the menu bar opens Bloodcast, a view or Settings. It can also pause the clipboard history, and is dimmed while it does. Hide it in Settings, General.

## Clipboard history

The last 60 copies, with a preview and the app each came from. Images count too, the newest ones up to 16 MB together. In Settings you can turn it off, leave out images or some apps, or have it forget each copy after an hour, 8 hours, a day or a week.

Cmd+F pins a copy, up to 40. Pinned ones stay on top and don't expire, until Bloodcast quits. To keep a copy for good, choose Save as Snippet or Save as Link in Cmd+K.

Paste As in Cmd+K turns a copy or a snippet into something else first: `UPPERCASE`, `Title Case`, `snake_case`, sorted lines, everything on one line, indented JSON, URL-encoded, Base64, or a color as RGB or HSL. The copy itself stays as it is.

<img src="clipboard.png" alt="Clipboard history with a preview" width="480">

## Files and screenshots

Files finds what Spotlight knows, by name. Choose where to look in Settings, Files. Screenshots shows those taken with macOS, and finds them by name, by day such as `yesterday`, or by the text in them. The first time, macOS needs about a minute to get ready for that.

Return opens a file, and pastes or copies a screenshot. Cmd+K has the rest, such as Open With and Move to Trash.

## Emoji and symbols

Type a name, a meaning or a face such as `:)`: `tada` finds 🎉, `lol` finds 😂 and `not equal` finds ≠. Return pastes. What you used last stands first, and Cmd+F keeps one at the very top. Cmd+K sets the skin tone and copies the name or the Unicode number.

## Menu items

Search for Menu Items, or give it a shortcut in Settings, Shortcuts. It lists what you can choose now in the menus of the app in front, with the shortcut of each. Return chooses it. Words from the menus count too: `file pdf` finds Export as PDF. It needs the permission below.

## Bookmarks

Search for Bookmarks, or give it a shortcut. It finds those of Chrome, Edge, Brave, Vivaldi, Opera, Chromium and Firefox by name, site or folder. Return opens one in your default browser. Bloodcast reads them when the view opens and keeps none. Firefox saves its own once a day, so new ones come later. Safari's need access to your whole disk, which Bloodcast doesn't ask for.

## Running processes

Search for Running Processes, or type `kill`. It lists your own apps and programs with the memory and the processor time they take, the helpers of an app in one row. Cmd+P sorts by either. Return quits an app or stops a program, after asking. Cmd+K has Force Quit, the process ID and the path. What the system needs to keep you logged in is left out.

## Pasting into other apps

macOS needs your permission, which also covers window commands and media keys. Turn on "Paste into other apps" in Settings, General: System Settings opens on the right page, and the switch turns on by itself once you have allowed it. Without it, Return and a snippet's shortcut copy instead.

- **macOS 27.3 and later:** on the System & App Protection Override page, click +, choose Bloodcast under Recently Requested, and allow every app or only the ones you pick. For those, choose Always.
- **Before that:** turn on Bloodcast under Accessibility.

Bloodcast is signed ad hoc, so macOS forgets this after each update and you have to allow it again. To avoid that, set `BLOODCAST_SIGN_ID` to a signing identity before building.

## Your files

Everything is in `~/.bloodcast/`, created on first run. Type `New Snippet` or `New Link` in the search to add one. To change one, choose Edit in Cmd+K. If you open a file yourself, press Cmd+R after an edit. A file or line that Bloodcast can't read is named in Settings, Search, and never written over.

| File | Holds |
|---|---|
| `settings.txt` | What the settings window shows, one `name = value` per line. Your comments stay |
| `commands.tsv` | One `name<TAB>kind<TAB>value` per line. `kind` is `url`, `shell` or `app` |
| `bindings.tsv` | Your aliases and shortcuts, one `target<TAB>alias<TAB>shortcut` per line. Made by your first change in Settings |
| `snippets/` | One `.md` or `.txt` file per snippet |
| `rates.tsv` | Exchange rates, while Convert currencies is on |
| `import-undo.json` | What your imports from Raycast changed, so that you can undo them |
| `favorites.txt`, `habits.tsv` | Written by Bloodcast. To start fresh, quit it and delete them |

A `url` that contains `{query}` asks what to put there. Find it by its name or alias and press Return, then type. The first five are also offered for whatever you type in the search:

```
Wikipedia	url	https://en.wikipedia.org/w/index.php?search={query}
```

A `shell` line runs in `zsh` from your home folder. The row shows the command before you run it, and Bloodcast tells you if it failed. It doesn't get Bloodcast's macOS permissions: a script that needs any asks for its own.

After `shell`, write `show` to see what the command prints, or `copy` to copy that. After any kind, `confirm` asks before it goes on:

```
Free disk space	shell show	df -h /
Commit hash	shell copy	git -C ~/Code/app rev-parse HEAD
Stop containers	shell confirm	docker stop {argument name="container"}
```

In `bindings.tsv`, either the alias or the shortcut can be empty. The name after `cmd:` is the one in `commands.tsv`:

```
app:/Applications/Discord.app	dc	
cmd:Play or Pause	sp	ctrl+option+p
view:clipboard	cb	cmd+shift+v
```

## Placeholders

Snippets and `commands.tsv` can hold these. Bloodcast fills them in when you use the text:

| Placeholder | Becomes |
|---|---|
| `{date}`, `{time}`, `{datetime}`, `{day}` | Now, the way your system writes it |
| `{clipboard}`, `{clipboard offset=1}` | The last text you copied, or the one before it |
| `{selection}` | The text that is selected in the app you came from |
| `{argument name="to"}`, `{query}` | What you type when Bloodcast asks |
| `{cursor}` | Nothing. The cursor goes there after pasting |
| `{snippet name="Signature"}` | Another snippet |
| `{uuid}` | A new random identifier |

- **Dates** take `offset="+1d -2h"` with `m`, `h`, `d`, `w`, `M` or `y`, `format="yyyy-MM-dd"` and `locale="fr-FR"`.
- **Arguments** take `default="you"`, and `options="kind, short"` for a list to choose from. The same name is asked once.
- **Changes** follow a `|`, as in `{clipboard | trim | uppercase}`: `uppercase`, `lowercase`, `trim`, `percent-encode`, `json-stringify` or `raw`.

In a link, values are percent-encoded unless you add `raw`. In a command they are passed as text and never run. Copies marked as secret are not filled in. Write `\{date}` to paste `{date}` itself.

## From Raycast

In Raycast, run Export Snippets or Export Quicklinks. Then click Import in Settings, Search and choose the `.json` file. Nothing changes until you click Import in the preview.

- **Snippets** become files in `snippets/`. A keyword becomes an alias, which finds the snippet but doesn't expand while you type. [Placeholders](#placeholders) work, except `{calculator}` and `{browser-tab}`.
- **Quicklinks** become lines in `commands.tsv`. Links that need a placeholder Bloodcast doesn't have, and files that run something, such as `.command`, are left out. The preview says why.
- **Names you already use** keep what you have, unless you choose Raycast's or both.

Undo in the same place takes back the last import, then the one before it. What you changed since stays, and what the import had replaced comes back beside it as `NAME before import`. Until then, `import-undo.json` holds it. Bloodcast can't read `.rayconfig` files.

## Updates

When a newer version is out, a pill at the bottom left of the palette says so. Click it for the releases page. Bloodcast never downloads or installs anything by itself: quit it, then replace the copy in Applications. If you installed it with Homebrew, run `brew upgrade --cask chloevpin/tap/bloodcast` instead.

## Privacy

Bloodcast goes online for one thing, and for a second one if you turn that on. It asks GitHub for the number of the latest release, when it starts, then every four hours, or hourly until it gets an answer. Check Now in Settings, About asks right away. GitHub sees your IP address, as with any visit, and Bloodcast sends nothing else about you. Turn it off in Settings, About.

Convert currencies in Settings, Search is off at first. While it is on, Bloodcast gets one public file with [exchange rates](https://www.ecb.europa.eu/stats/policy_and_exchange_rates/euro_reference_exchange_rates/html/index.en.html) from the European Central Bank, once a day at most, and less often when no new ones are due. When none come, it tries again after one, two and then every four hours. The bank sees your IP address and nothing of what you type: the converting is done here, through the euro where neither currency is one. The rates are kept in `rates.tsv` in your folder, readable only by your account. Turning it off deletes that file.

What you copy stays in memory and is never written to disk, unless you save it as a snippet. The text in your screenshots is read on this Mac and kept in a file only your account can open, `~/Library/Caches/io.github.chloevpin.bloodcast/screenshots.tsv`. Turning it off in Settings, Files deletes that file. Anything a password manager marks as secret is never read, or is removed if the mark comes late. A password copied from an app that doesn't mark it stays in the history until you delete it or quit. One that Bloodcast makes up is marked, and never in the history.

## If something doesn't work

- **Option+Space does nothing, opens two apps or can't be recorded.** Another app has it too, which Bloodcast can't always tell. Change or turn it off in that app, such as Raycast, ChatGPT or Claude, then record it again. Or open Bloodcast from Applications, press Cmd+, and record another one.
- **There is no Dock icon.** That is intended. One shows only while Settings is open. Open at login is in Settings, General.
- **macOS asks for permission.** It does so the first time you use dark mode, Empty Trash, log out, restart or shut down, and when Bloodcast first shows a file or screenshot from Desktop, Documents or Downloads.

## Limits

- Currencies: the 29 that the European Central Bank has rates for, and the euro. The rates are from the last working day.
- Files are found by name, not by what is in them.
- Lock Screen uses a private macOS call, because there is no public one.
