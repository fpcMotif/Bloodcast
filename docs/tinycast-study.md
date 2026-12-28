# Tinycast study notes

[Tinycast](https://github.com/abue-ammar/tinycast) (commit `d86200b`, 2026-12-24) is a native macOS
launcher in SwiftUI and AppKit. It was the reference for Bloodcast's look and scope.

**Clean-room rule.** Tinycast is AGPL-3.0. Its docs and screenshots were read to learn behaviour and
proportions. No code, text or assets were copied, and Bloodcast shares no source with it.

## What was taken as direction

- One dark glass panel with large continuous corners; the desktop shows through.
- A big borderless search field, a small section label, then icon rows.
- No dividers between rows. Glass is for the panel and the controls floating on it, not for rows.
- The main action is always named, with its key beside it.

## Where Bloodcast differs

- Its own look: greys only, but for one crimson key on the row that Return acts on, and a bolt for a mark.
- The main action is named on the row itself, and so is the button for the rest. The footer has Settings and the keys that work now.
- Clips and snippets are views of their own, with the full text on a sheet beside the list.
- Tinycast uses SwiftUI's glass. Bloodcast places `NSGlassEffectView`s between two Metal views, so rows
  slide beneath the footer and menus.
- Learned ranking uses Bloodcast's own rule: one point per use, halving every two weeks.
- The settings window edits plain text files, which you can edit too.

## Features

| Tinycast | Bloodcast | Status |
|---|---|---|
| Global shortcut | Option+Space, or any other you record | Done |
| App search and launch | Fuzzy search, real icons | Done |
| Favorites, suggestions | Both, plus learned ranking and Cmd+F | Done |
| Aliases | One for each app, command, view, snippet, settings pane or system action, with an optional global shortcut | Done |
| Calculator | Arithmetic, percentages, units, currencies, dates, time zones, bases, tips | Done |
| Clipboard history | 60 copies in memory, images included, preview, pins, delete, expiry, secrets skipped | Partial: pins last until it quits, no saving |
| Paste into the previous app | Return, once macOS allows it | Done |
| Snippets | Files, with preview, pasting and placeholders | Partial: no keyword expansion |
| Quicklinks | `url` lines, with `{query}` and other placeholders | Done |
| Custom commands | `shell` lines in `commands.tsv`, with arguments, output, confirmation, failures reported | Done |
| System actions | 29 actions, confirmation where it matters | Done |
| System Settings panes | 32 panes | Done |
| Action menu (Cmd+K) | Glass menu at the row, also on a right click | Done |
| Liquid Glass | Native panel, controls and menus, over live rows | Done |
| Settings window | macOS sidebar with six pages | Done |
| Menu bar icon | Opens the palette, a view or Settings, and pauses the clipboard history | Done |
| Backup, iCloud sync | Plain files | Out of scope |
| Raycast import | Snippets and quicklinks, from Raycast's plain JSON exports | Partial: no settings or clipboard history |
| AI chat, quick actions, dictation, MCP | None | Out of scope |
| Emoji picker | Emoji and symbols, by name or meaning, with skin tones | Done |
| Notes, calendar, camera, widgets | None | Out of scope |
| File search | By name, through Spotlight | Done |
| Screenshot search | By day or the text in them | Done |
| Browser bookmarks | Of Chromium browsers and Firefox, not Safari | Done |
| Menu search | What the app in front offers now, with its shortcuts | Done |
| Apple Shortcuts, deeplinks | None | Out of scope |
| Window management | 31 commands and a list of open windows. No layouts or rooms | Done |
| Updates | Tells of a newer version and opens the releases page | Partial: installs nothing |
| Uninstaller | None | Out of scope |
