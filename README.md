# Clothbound

A calm, local-first EPUB and PDF reader for Linux and [Omarchy](https://omarchy.org) ([clothbound.app](https://clothbound.app/linux/)): your books, academic papers, and saved web articles in one library, a quiet page to read them on, natural offline and cloud voices to read aloud, an adaptive Story & Study Companion, and a standalone WebEngine-free local MCP server.

Clothbound follows your Omarchy theme, language, and window corner rounding (with **Match desktop / Rounded / Sharp** and **Light / Dark** overrides in Settings), is driven from the keyboard (and works just as well with a mouse or touchpad), and never modifies your book files.

![Clothbound reading The Time Machine](screenshot.png)

## Contents

- [Features](#features)
- [Intelligence: where it runs](#intelligence-where-it-runs)
- [System requirements](#system-requirements)
- [Install](#install)
- [Keyboard shortcuts](#keyboard-shortcuts)
- [CLI & MCP commands](#cli--mcp-commands)
- [Changelog & License](#changelog--license)

## Features

![The Clothbound library: shelves, collections, online catalogs, and Continue reading](screenshot-library.png)

- **A local-first library** for EPUBs, PDFs, and saved web articles:
  - Watched folders that keep your files untouched, edition grouping, drag-and-drop collections, cover grid & compact list views, a Continue reading hero card, and reading stats (time read, daily streak, 14-day activity). `Ctrl+B` folds the sidebar.
  - **Add from URL (`Ctrl+Shift+U`)**: paste any web article URL to save a clean, offline EPUB on your **Articles** shelf, or fetch arXiv, alphaXiv, Hugging Face Papers, and direct EPUB/PDF links straight into your library.
  - **OPDS 1.2 & 2.0 Catalogs (`Ctrl+Shift+O`)**: browse Standard Ebooks, Unglue.it, Open Library, and Standard Ebooks (Patron) — or connect your own Calibre-Web, Kavita, or Komga servers (credentials stored in the system keyring, with in-memory feed caching and fast IPv4 failover).
- **Command Palette (`Ctrl+K`)**: instant off-UI-thread fuzzy search across book titles, **full-text passages** (local SQLite FTS5, with new books indexed automatically), passages close **in meaning** (`int8`-quantized SIMD embeddings), chapters, cross-book highlights & notes, page/percentage jumps, and every action (`Tab` switches between *Everything* and *This book*).
- **A calm page to read on**:
  - **EPUB**: zero-flash double-buffered spreads or continuous scroll, drop caps, hyphenation, margin notes beside highlights, five reading themes (*Omarchy*, *Paper*, *Sepia*, *Dusk*, *Night*) with automatic dark-theme contrast normalization (including Calibre EPUBs), intentional desktop page turns (keyboard, wheel/swipe, scrubber, or footer `‹`/`›` buttons — never accidental edge clicks), optional hardcover **page-turn sound** (auto-mutes while listening and stays silent at book boundaries), and live typeface preview in Settings.
  - **Academic PDF craft**: hue-preserving theme-recolored pages with automatic white-margin cropping, tiled viewport rendering & cursor-focal zoom, **preset view modes** (`0` Fit page · `W` Fit width · `1` Actual) with full text selection in every mode (`Middle-drag` or `Alt+drag` to pan), **Next** and **Previous** that keep the same part of a zoomed page in view, **Visual Snip & Explain (`X`)** (Explain, Copy LaTeX, Extract Table, Ask…), **Zero-Jump Quick-Look Peek Card** for clickable figures & citations, and automatic **arXiv / DOI** detection with one-click **BibTeX / APA** copy.
- **Highlights, notes & bookmarks (`M` / `B`)**: W3C text-quote anchoring, undo/redo, cross-book search, Obsidian/Readwise Markdown export, and `clothbound-mcp notes` / `clothbound notes` on the CLI.
- **Sync and backup** — Sync notes with Syncthing, Nextcloud, or Git. If a highlight changes on another device, the reader refreshes and lets you copy an unsaved draft. Sync identifies damaged backups and leaves them untouched.
- **Natural read-aloud (`P`)**:
  - Adaptive **44 px / 86 px floating narration pill** with sentence highlighting, ±15 s skip, speed control, chapter scrubber, sleep timer, media keys (MPRIS), and **continuous background playback while browsing your Library** (with a floating mini-player to jump straight back to the book).
  - **Built-in offline voices** (Kokoro, Pocket TTS, and Piper across 42 languages — free, private, on this computer), **Cloud voices** (**ElevenLabs** 24 kHz PCM streaming + native 3-preview Voice Designer, **OpenAI** 13-voice `gpt-4o-mini-tts` PCM streaming including `marin` & `cedar` + persona Voice Designer, and **Gemini** styles — decoupled from your text AI provider, plus 4-family **Full-Cast narration**), and **Studio voices** (local OpenAI-compatible TTS servers). Export offline narration as chaptered **M4B audiobooks**.
- **Adaptive Story & Study Companion (`C`)**:
  - Switch cleanly between **Story mode** (*Ask*, *Previously…*, *Who's who*, *Pictures* with a per-book Visual Bible and consistent reference images) and **Study mode** (*Ask*, *Brief*, *Glossary* with **Smart Scope**: *Up to here* · *Whole book* · *This shelf*).
  - **Up to here** keeps whole-book conversations and later answers out of the chat and the messages sent to the model. When you turn back a few pages, those later answers stay saved for when you read on.
  - Smooth GPU-lockstep docking beside both EPUBs and PDFs, **offline LaTeX math** (zero CDN), reply read-aloud, left-edge drag resize (double-click snaps to 384 px), and inline *Define* (offline `sdcv` StarDict or model), *Explain*, and *Translate*.
- **Standalone Local MCP Server (`clothbound-mcp`)**:
  - WebEngine-free read-only stdio JSON-RPC 2.0 server (~31 ms startup, zero Qt WebEngine/QML/Multimedia linkage; also available via `clothbound mcp`) so your local coding and research agents (Antigravity, Claude Code, Cursor, Codex) can query `list_books`, `search_library`, `search_passages`, `get_book_outline`, `read_passage`, and `list_marks` privately — one-click **Copy MCP config** in **Settings › Intelligence**.
- **Desktop craft & 50 languages**:
  - Live Omarchy theme & Hyprland rounding matching, automatic GNOME / KDE / COSMIC / Flatpak desktop light & dark mode via XDG Desktop Portal, **Corners (`Match desktop | Rounded | Sharp`)** and **Reduce motion** in **Settings › General**, native Wayland D-Bus tray integration, one-click **Report issue** diagnostics in **Settings › About**, and 50 fully translated interface languages.

## Intelligence: where it runs

Everything that uses a model is optional — Clothbound is a complete offline reader without one. Choose your text, illustration, and voice providers independently in **Settings (`Ctrl+,`) › Intelligence** and **Settings › Voices**:

| Feature | Cloud (BYOK) | Hybrid | This computer |
|---|---|---|---|
| Narration | ElevenLabs, OpenAI (`gpt-4o-mini-tts`), or Gemini voices (decoupled from text AI; 4-family Full Cast) | Offline Kokoro / Piper / Pocket or cloud voices (ElevenLabs / OpenAI / Gemini) | Built-in (Kokoro / Piper / Pocket) or Studio |
| Styles, Define, Translate, Who's who / Glossary | OpenAI, Anthropic, Gemini, or OpenRouter | This computer (Ollama / local server) | This computer |
| Explain, Previously / Brief, Ask, PDF Snip | OpenAI, Anthropic, Gemini, or OpenRouter | Cloud (OpenAI / Anthropic / Gemini / OpenRouter) | This computer (Ollama text & vision) |
| Search by meaning | Gemini | This computer | This computer |
| Illustrate (per-book Visual Bible) | OpenAI or Gemini | OpenAI or Gemini | Off |

Clothbound never bundles a language model or sends book text without consent. You can preview cloud costs and set a monthly budget as low as `$0`. Cloud narration reserves the estimated cost of each pending request. Failed or cancelled requests release that amount. Local mode guides you through Ollama setup or detects existing `llama-server`, LM Studio, or vLLM endpoints automatically.

## System requirements

| Use case | RAM | CPU / GPU | Disk |
|---|---|---|---|
| Read, FTS5 search, marks, OPDS, MCP, offline audio playback | 4 GB | Any `x86_64` or `aarch64` | — |
| Everything with Cloud AI & Cloud Voices (your own API keys) | 8 GB | Any | Up to 4 GB audio cache |
| Built-in offline voices (Kokoro / Piper / Pocket TTS) | 8 GB | 4+ cores (AVX2 or ARM dotprod) | 0.2–0.6 GB |
| + small local model (2–4B): Define, Translate, Glossary, embeddings | 16 GB | GPU helpful | ~5 GB |
| + larger local model (9–12B): Ask, Brief, PDF Snip vision | 32 GB (or 16 GB + 8–12 GB VRAM) | Dedicated GPU (8–12 GB VRAM) or 32 GB unified memory | ~12 GB |

## Install

### Flatpak / Flathub (`app.clothbound.Reader`)

The [v0.7.1 release](https://github.com/orcawhisperer/clothbound/releases/tag/v0.7.1) includes a prebuilt `x86_64` Flatpak for Ubuntu, Fedora, Debian, Linux Mint, Pop!_OS, openSUSE, NixOS, and SteamOS. To build on `aarch64`, follow the [Flatpak build instructions](flatpak/README.md).

```sh
flatpak remote-add --if-not-exists --user flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install --user -y flathub org.kde.Platform//6.10
curl -fLO https://github.com/orcawhisperer/clothbound/releases/download/v0.7.1/clothbound-0.7.1-x86_64.flatpak
flatpak install --user -y ./clothbound-0.7.1-x86_64.flatpak
flatpak run app.clothbound.Reader
flatpak run --command=clothbound-mcp app.clothbound.Reader
```

### Arch Linux & Omarchy (`pacman`)

Download the prebuilt `x86_64` package and check it against the [signed checksums](https://github.com/orcawhisperer/clothbound/releases/download/v0.7.1/SHA256SUMS) before installing. The [quick installer](#quick-installer-script) verifies the download automatically.

```sh
curl -fLO https://github.com/orcawhisperer/clothbound/releases/download/v0.7.1/clothbound-0.7.1-1-x86_64.pkg.tar.zst
sudo pacman -U ./clothbound-0.7.1-1-x86_64.pkg.tar.zst
```

On `aarch64` (or to build a local Arch package), run `makepkg -si` inside [`pkgbuild/`](pkgbuild/PKGBUILD) — or use the verified installer script below, which handles `pacman` on `x86_64` and `makepkg` on `aarch64` automatically.

### Quick installer script

Prefer one command that auto-detects Arch / Omarchy (`pacman` / `makepkg`) or Flatpak and verifies `SHA256SUMS` checksums and signatures? [Read the installer script](https://clothbound.app/install.sh) first, then run:

```sh
curl -fsSL https://clothbound.app/install | bash
```

### Build and install from source

Or build and install from a clone (both `clothbound` and `clothbound-mcp`, externalized i18n catalogs, `.desktop` entry, and icon):

```sh
git clone https://github.com/orcawhisperer/clothbound.git
cd clothbound
./bin/install
```

### Build & test from source

Clothbound uses **CMake 3.24+** (C++20, Ninja or Unix Makefiles, Qt 6):

```sh
./bin/build                    # CMake Release build -> ./build/clothbound and ./build/clothbound-mcp
./bin/test                     # builds & runs the full offscreen QtTest + Chromium E2E suites (321 tests)
./bin/test --asan              # runs tests under AddressSanitizer + UBSan
./bin/test --tsan              # runs concurrency & palette stress tests under ThreadSanitizer
./bin/bench                    # runs C++ core micro-benchmarks and headless startup/memory benchmarks
./bin/translate check --strict # verifies all 50 translation catalogs (0 missing, 0 orphan)
```

## Keyboard shortcuts

| Library | |
|---|---|
| `← → ↑ ↓` / `h j k l` | Move between books |
| `↵` | Open the book, or choose an edition |
| `Space` | Continue the book you were reading |
| `/` or `Ctrl+F` | Filter the library |
| `Ctrl+K` | Command Palette: books, full-text passages, notes, and actions |
| `Ctrl+Shift+U` · `Ctrl+Shift+O` | Add from URL · Browse OPDS catalogs |
| `I` · `S` · `G` · `V` · `A` | Details · sort · group editions · grid/list · add folder |
| `Ctrl+B` | Fold or show the sidebar |

| Reading | |
|---|---|
| `Space` `→` `l` `j` / `Shift+Space` `←` `h` `k` | Next / previous page (or spread) |
| `[` `]` | Previous / next chapter |
| `0` · `W` · `1` · `+` `−` | PDF: Fit page · Fit width · Actual size · zoom (EPUB: text size) |
| `X` | PDF: Visual Snip & Explain |
| `T` · `G` | Table of contents · go to page or percentage |
| `Tab` | Show or hide reading controls |
| `/` or `Ctrl+F`, then `n` `N` | Search in book, next / previous match |
| `B` · `M` | Toggle bookmark corner fold · highlights, notes & bookmarks |
| `C` | Toggle Story / Study Companion |
| `A` · `D` | Appearance popover · cycle reading theme |
| `Ctrl+Z` · `Ctrl+Shift+Z` | Undo · redo mark changes |
| `Esc` | Close active overlay, or return to the library (keeps audio playing) |

| Listening | |
|---|---|
| `P` · `Shift+P` | Listen / pause · stop (works in the Library too) |
| `Shift+←` `Shift+→` | Skip back / forward 15 seconds |
| `,` `.` | Previous / next paragraph |
| `<` `>` | Slower / faster |
| `V` | Choose narrator, style, full cast, or export M4B audiobook |

`Ctrl+K` opens the Command Palette anywhere, `Ctrl+,` opens Settings, `?` opens the full shortcut sheet, `F` / `F11` toggles full screen, and `Q` quits.

## CLI & MCP commands

### Standalone WebEngine-free `clothbound-mcp`

For local AI agents and fast read-only terminal queries without loading Qt WebEngine, Qt Quick, Qt QML, or Qt Multimedia, use the standalone `clothbound-mcp` binary (opens `library.sqlite` and `index.sqlite` strictly read-only with `QSQLITE_OPEN_READONLY` and `PRAGMA query_only=ON`):

```sh
clothbound-mcp [mcp]                         # run the read-only local stdio JSON-RPC 2.0 MCP server (default)
clothbound-mcp list [--json]                 # list books in the library with reading progress
clothbound-mcp search <query> [--json]       # read-only full-text FTS5 + lexical search
clothbound-mcp notes [book] [--json]         # export highlights, notes & bookmarks (one book or whole library)
clothbound-mcp --version | --help            # version and usage
```

### Full `clothbound` CLI

Every CLI command works headless without a display and supports `--json`:

```sh
clothbound [open] [book]                     # open the library, or a book where you left off
clothbound add <folder-or-book>...           # add books or folders to the library
clothbound list                              # list books with reading progress
clothbound info <book>                       # metadata and table of contents
clothbound search <query>                    # full-text search across your offline library
clothbound notes <book>                      # export highlights, notes, and bookmarks as Markdown
clothbound mcp                               # run the read-only local stdio MCP server (or use clothbound-mcp)
clothbound voices [list|install|remove|bench] # manage built-in offline voices
clothbound ai [status|key|forget|local]      # inspect Cloud AI / Voice usage, keys & local models
clothbound ai key --provider <gemini|openai|anthropic|openrouter|elevenlabs>
clothbound skill [install]                   # install the Clothbound skill for coding agents
```

## Changelog & License

See [CHANGELOG.md](CHANGELOG.md) for release notes and [CONTRIBUTING.md](CONTRIBUTING.md) for contributor guidelines and the Trademark & Brand Notice.

Clothbound is licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** ([LICENSE](LICENSE)).

### License & Philosophy

Following `v0.5.2`, Clothbound moved from MIT to **GPL-3.0-or-later**. This keeps Clothbound free and open source for the Linux community forever, guarantees every improvement stays open under copyleft, and prevents closed-source repackaging or clones. Contributions follow standard `GPL-3.0-or-later` inbound = outbound with no CLA required.

- **Prior releases (`v0.5.0`–`v0.5.2`)** remain licensed under the MIT License historically.
- **Bundled fonts:** **Literata** ([src/fonts/OFL.txt](src/fonts/OFL.txt)) and **Inter** ([src/fonts/Inter-OFL.txt](src/fonts/Inter-OFL.txt)) remain under the **SIL Open Font License 1.1 (`OFL-1.1`)**.
- **Original MIT notices preserved:** Small Linux desktop integration pieces originally adapted from Omacut and Hype (in `src/app/portalfilepicker.cpp`, `src/app/portalfilepicker.h`, `src/app/theme.cpp`, `src/app/translator.cpp`, `src/app/cli.cpp`, and app bootstrap patterns in `src/app/main.cpp`) retain their original MIT License notices (Copyright (c) 2026 David Heinemeier Hansson). American English hyphenation patterns (`src/reader/hyphenation/hyph-en-us.*.txt`, Copyright (C) 1990, 2004, 2005 Gerard D.C. Kuiken) retain their original permissive notice.
- **Runtime & optional voice components:** Clothbound uses Qt 6 (LGPL) and Qt WebEngine. Built-in offline voices use [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx) (Apache-2.0) with [Kokoro](https://huggingface.co/hexgrad/Kokoro-82M) (Apache-2.0), [Pocket TTS](https://github.com/kyutai-labs/pocket-tts) (CC BY 4.0), and [Piper](https://github.com/rhasspy/piper) voices (per-voice license shown in Settings › Voices), downloaded only when requested; sherpa-onnx's `espeak-ng` component is GPL-3.0.
