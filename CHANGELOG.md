# Changelog

## Unreleased

- Pin copies in the clipboard history with Cmd+F. They stay on top and don't expire until Bloodcast quits
- New Snippet and New Link in the search, and Save as Snippet and Save as Link for a copy
- Paste As in Cmd+K turns a copy or a snippet into something else first: other letter case, `snake_case`, sorted lines, indented JSON, URL-encoded, Base64, or a color as RGB or HSL
- Edit a snippet, show its file or move it to the Trash from Cmd+K
- Placeholders in snippets, links and commands: `{date}`, `{clipboard}`, `{selection}`, `{argument}`, `{cursor}` and more. Snippets that have them as plain text need a backslash now: `\{date}`
- Links and commands can ask for several things, with defaults and lists to choose from
- `shell show` in `commands.tsv` shows what a command prints, `shell copy` copies it, and `confirm` asks first
- The import from Raycast keeps placeholders and takes links with several arguments
- Emoji & Symbols: find any emoji or symbol by name or meaning, with the ones you used last first, your skin tone, and Return to paste it
- Window commands: halves, thirds, quarters, center, maximize, restore, next display and more, from the search, an alias or a global shortcut
- Open Windows lists every window, and Return goes there
- Menu Items finds what is in the menus of the app you came from, and Return chooses it
- Bookmarks finds those of Chrome, Edge, Brave, Vivaldi, Opera and Firefox by name, site or folder
- More system actions: volume, media keys, Wi-Fi, eject, hide or quit all other apps and more. Quitting and everything else that could cost work asks first
- Passwords, PINs, UUIDs, random numbers, dice and coins: type `new password`, `uuid`, `random 1-100` or `2d6`
- Type a color, such as `#c8152f`, to see it and to get it as RGB, HSL or hex. Pick Color copies one from the screen
- Keep Awake keeps the computer and its display on, for as long as you like or for 1 or 4 hours
- Timers: type `timer 10m`, `timer 25 min tea` or `remind me in 20 minutes to call`. The time left stands on top of the search, and a sound and a message tell when it is up
- Running Processes shows what each app and program takes, with its helpers in one row, and quits or stops it
- The calculator answers dates and times (`days until march 3`, `3pm london in new york`), number bases, tips, discounts and split bills, and knows about 150 units
- It converts currencies (`100 usd to eur`) once you turn that on in Settings, Search. While it is on, Bloodcast gets the European Central Bank's rates once a day. Nothing you type leaves your computer

## 0.1.4

- Looks for a newer version every four hours instead of once a day, and at once with Check Now in Settings, About
- The palette no longer goes away when it is opened right after Settings, when macOS takes the keyboard for a moment, or when Quick Look is closed while it still opens

## 0.1.3

- Runs on Intel Macs too, from macOS 15
- Stays over a full-screen app while the Settings window is open
- Never waits for macOS to make the icon on the About page
- The shortcut works right after Settings was opened from the menu bar. It did nothing until Bloodcast had been opened another way

## 0.1.2

- Aliases: give an app, command, view, snippet, settings pane or system action a short name, such as `dc` for Discord
- Global shortcuts for the same things
- A Shortcuts page in Settings for both
- Runs on macOS 15 and later, on Apple silicon. Liquid Glass still needs macOS 26, and before that Bloodcast draws its own controls
- Uses less memory while hidden: about 9 MB instead of 39 on the Mac it was measured on
- Opens over full-screen apps instead of moving to the desktop. While the Settings window is open it still moves there
- The highlight glides from row to row and carries the Return key with it. Menus drop from their row, views fade in, and the palette rises as it opens. Closing and typing stay instant
- Nothing moves when Reduce motion is on in System Settings
- The search puts initials first, such as `vsc` for Visual Studio Code, and an exact name before anything you use more
- The calculator shows the sum above a larger answer. It takes `100 + 20% of 50` and decimal commas, and leaves dates and phone numbers alone. `log` is now base 10, and `ln` is the natural one
- Shortcuts in menus look like keys
- A new Settings window with real macOS controls, a sidebar you can search and all shortcuts in one table. It always opens in front, and follows light and dark
- Files: find files by name, narrow them to a kind and see the details. Open Quick Look with Cmd+Y, choose another app to open one, or move it to the Trash. The search shows a few as well
- Screenshots: shown as pictures, and found by their day or the text in them. The text is read on your Mac, and you can turn that off. Return pastes or copies the image
- Clipboard history keeps images, and can show only text, links, colors or images
- Choose apps whose copies are never kept. Passwords and Keychain Access are on that list from the start
- Choose the search engine: Google, DuckDuckGo, Bing, Ecosia or Kagi
- A button for each view, and the keys that work on the selected item at the bottom
- Import snippets and quicklinks from Raycast in Settings, Search. You see every change first, choose what happens to names you already use, and can undo every import
- Links with `{query}` are found by their name or alias, take a shortcut, and ask what to look for. The search offers the first five for any text
- Look up a word in Dictionary
- Recording a shortcut says why nothing changed when another app comes forward, or keeps that shortcut for itself
- VoiceOver says what is selected as you move through the list and the menus
- Text stands out more when Increase contrast is on in System Settings
- Searching the clipboard history finds only copies that have the words you typed
- Dividing by zero has an answer
- Pasting is only offered when there is an app to paste into

Thanks to [Seigiard](https://github.com/Seigiard) for macOS 15 support, smaller builds and better checks, and for proposing aliases and shortcuts, and to [lucrbvi](https://github.com/lucrbvi) for reporting the full-screen problem.

## 0.1.1

- A new look: quieter, with one crimson key on the row that Return acts on
- The highlight follows the pointer. The button on a row, or a right click, shows what else you can do with it
- A settings window, on Cmd+, : shortcut recorder, open at login, how long to keep copies, what to search
- An icon in the menu bar opens the palette, a view or Settings, and pauses the clipboard history
- Tells you when a newer version is out. It asks GitHub once a day, which you can turn off in Settings, About
- Pasting into other apps is a switch, and opens the right page of System Settings on macOS 27.3 and later
- Clips say which app they came from and when. They can be forgotten after an hour, a day or a week
- Cmd+Return does the second thing on the menu, such as Show in Finder
- Search ignores accents, takes words in any order and offers the closest names after a typo
- System Settings panes have their real icons, and apps with the same name can be told apart
- Calculator: `1,000+2`, `3x4`, `10÷4`, `100+10%`, `2(3)` and `0xff` work, and very long input no longer crashes it
- Your own commands no longer run with Bloodcast's macOS permissions. One that needs any asks for itself
- The row shows what a command will run, and Bloodcast tells you when one fails
- A text that its app marks as secret a moment late is removed from the clipboard history
- Files that can't be read are named and left alone, never written over
- Lock Screen only counts as done when macOS says so
- The app is signed with the hardened runtime, and asks properly before it controls Finder or System Events
- Fixes a crash at every launch after `habits.tsv` was damaged
- Now needs macOS 26

Thanks to [prezus](https://github.com/prezus), whose pull requests pointed out many of the problems fixed here.

## 0.1.0

First release.

- App search with favorites and learned ranking
- Calculator, percentages and unit conversion
- Clipboard history with a preview, and pasting into the previous app
- Snippets, links and shell commands from plain text files
- System actions and 32 System Settings panes
- Native Liquid Glass on macOS 26 and later
