# Contributing to Clothbound

Contributions — bug fixes, packaging improvements, translations, and thoughtful feature PRs — are warmly welcome.

Please read our [Code of Conduct](CODE_OF_CONDUCT.md) before participating. It explains how we can make Clothbound welcoming for everyone and how to report a concern privately.

## License

Clothbound is a Linux desktop application licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** — see [LICENSE](LICENSE). Contributions follow standard **GPL-3.0-or-later inbound = outbound** (no CLA required): by submitting a pull request, you confirm that your contribution is your original work (or that you have permission to submit it) and license it under `GPL-3.0-or-later`.

Bundled typefaces (**Literata** and **Inter**) remain under the **SIL Open Font License 1.1 (`OFL-1.1`)** ([`src/fonts/OFL.txt`](src/fonts/OFL.txt), [`src/fonts/Inter-OFL.txt`](src/fonts/Inter-OFL.txt)), and small Linux desktop integration pieces originally adapted from Omacut and Hype retain their original MIT License notices.

## Trademark & Brand Notice

The name **"Clothbound"** and the Clothbound app icon (`pkgbuild/clothbound.svg`) identify official releases from this project. Forks and modified builds are always welcome under `GPL-3.0-or-later`, provided they use a distinct name and app icon so users are not confused about which release is official.

## Design principles

Before proposing large changes, keep Clothbound's core invariants in mind:

- **Local-first & non-destructive**: User book files are read where they live and never modified.
- **Zero external CDNs**: Everything in the app and `clothbound.app` works offline without third-party font/script hosts.
- **Public Qt 6 API only**: Never link against `@Qt_6_PRIVATE_API` symbols so binaries stay stable across Qt6 updates.
- **Strict headless layering**: Keep `clothbound_headless` and `clothbound_mcp` (`src/mcp/`) completely free of `QtWebEngine`, `QtQuick`, `QtQml`, `QtMultimedia`, and `src/app/` includes so `clothbound-mcp` stays lean, fast, and strictly read-only.
- **Calm, keyboard-first UI**: Keep chrome unobtrusive, respect `theme.reducedMotion` and `theme.radius` (`Ui.radius(..., theme.radius)`), and guard single-key shortcuts when text fields have focus.

## Development setup

Clothbound builds with **CMake 3.24+** (C++20, Ninja or Unix Makefiles, Qt 6). On Arch Linux / Omarchy:

```sh
./bin/build                    # CMake Release build -> build/clothbound and build/clothbound-mcp
./bin/test                     # builds & runs offscreen QtTest suites (clothbound_tests, tst_concurrency, tst_webengine_e2e)
./bin/test --asan              # runs the test suite with AddressSanitizer + UBSan
./bin/test --tsan              # runs tst_concurrency with ThreadSanitizer
./bin/bench                    # runs C++ core micro-benchmarks and headless startup/memory benchmarks
./bin/translate check --strict # validates all 50 translation catalogs (0 missing, 0 orphan)
```

### Standalone `clothbound-mcp` binary

`./bin/build` produces both `build/clothbound` (full GUI + CLI) and `build/clothbound-mcp` (WebEngine-free read-only stdio MCP server and headless CLI):

```sh
./build/clothbound-mcp [mcp]                 # read-only stdio JSON-RPC 2.0 MCP server (default)
./build/clothbound-mcp list [--json]         # list books (read-only)
./build/clothbound-mcp search <query> [--json] # read-only FTS5 + lexical search
./build/clothbound-mcp notes [book] [--json] # export marks as Markdown or JSON
```

The [Linux product page](https://clothbound.app/linux/) and its [Linux installer](https://clothbound.app/install.sh) are maintained separately. For a website or installation issue, include the URL and affected Linux release. Do not include credentials or private library paths.

## Pull requests

- Keep PRs focused and include regression tests in `tests/` for bug fixes or new behavior.
- For UI changes, attach a screenshot (and test both dark/light or rounded/sharp modes when relevant).
- Check that `./bin/build`, `./bin/test`, `./bin/translate check --strict`, and `qmllint` (0 warnings on edited QML files) pass cleanly, and that the application CI passes.
