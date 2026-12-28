<img src="assets/icon.png" alt="Bloodcast" width="80">

# Bloodcast

A small macOS launcher written in [Blood](https://github.com/anomalyco/blood), with native Liquid Glass. It opens apps, does quick math, keeps your clipboard history, finds files and screenshots, and runs your own commands.

**What you copy stays in memory, on your Mac.** Bloodcast never writes it to disk and never sends it anywhere.

## Install

Download the zip from [Releases](https://github.com/ChloeVPin/Bloodcast/releases/latest), open it and move Bloodcast to Applications. It needs macOS 15 or later, on Apple silicon or Intel, and macOS 26 for Liquid Glass.

Or use [Homebrew](https://brew.sh), which gets the same zip:

```sh
brew install --cask chloevpin/tap/bloodcast
```

> [!WARNING]
> **Bloodcast is not notarized, which means Apple has not checked it. macOS blocks each version you download until you allow it.** Try to open it once, then choose Open Anyway in System Settings, Privacy & Security. Notarizing needs a paid Apple Developer membership, which Bloodcast doesn't have.
>
> **Why a zip and not a dmg?** A dmg would be blocked in the same way. Both only carry the app, and the zip has `Bloodcast.app` directly inside.
>
> **Why does `make-app.sh` build the app and not download and install it?** A download would be blocked. An app you build on your own Mac isn't a download, so it opens without that step. The `cp` line below then puts it in Applications. If you don't want to build anything, use the zip or Homebrew.

To build it yourself, you need a Mac with Apple silicon, Apple's command line tools and Blood 0.0.25. Build with the macOS 26 SDK or later to get Liquid Glass.

```sh
git clone https://github.com/ChloeVPin/Bloodcast
cd Bloodcast
./scripts/make-app.sh
cp -R dist/Bloodcast.app /Applications/
open /Applications/Bloodcast.app
```

## Usage

Press **Option+Space**, type a few letters, press **Return**. **Cmd+K** or a right click shows what else you can do with a result.

<img src="docs/screenshot.png" alt="Bloodcast with the menu of an app open" width="480">

## Documentation

[Guide](docs/guide.md) · [Architecture](docs/architecture.md) · [Changelog](CHANGELOG.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md)

## License

[MIT](LICENSE). Icons, and the bolt in the logo, by [IconMCP](https://iconmcp.com), also [MIT](THIRD_PARTY.md). Inspired by [Tinycast](https://github.com/abue-ammar/tinycast), with [no shared code or assets](docs/tinycast-study.md) and no affiliation.
