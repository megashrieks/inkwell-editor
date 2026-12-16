# Inkwell Editor

Inkwell Editor: a fast native rich-text and Markdown editor built with Inkwell UI.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/megashrieks/inkwell-editor/assets/editor-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="https://raw.githubusercontent.com/megashrieks/inkwell-editor/assets/editor-light.png">
  <img alt="Inkwell Editor main workspace" src="https://raw.githubusercontent.com/megashrieks/inkwell-editor/assets/editor-light.png">
</picture>

## Highlights

- **Native GPU rendering**: Direct3D 11 on Windows, OpenGL on Linux (X11), and Metal on macOS, with zero runtime framework overhead.
- **Live Markdown editing**: headings, lists, task items, blockquotes, fenced code blocks, tables, inline formatting, and clean round-trip Markdown serialization.
- **Modular plugin architecture**: slash commands (`/`), `@mentions`, wiki page links (`[[...]]`), floating link popover, and keyboard-driven block reordering.
- **Document outline**: live heading outline sidebar with click-to-jump navigation.
- **Find and replace**: document-wide inline match highlighting, Match Case and Whole Word filters, next/previous stepping, Replace, and single-undo Replace All.
- **File workflow**: crash-safe atomic saving with external disk-change detection, persisted Recent Files (`File > Open Recent`), drag-and-drop Markdown/text open, and standalone HTML5 export (`File > Export > HTML...`).
- **In-app theme switcher**: pick any Inkwell theme and Light, Dark, or System mode directly from the title bar with live preview and persisted settings.
- **Tiny standalone binary**: compiled with Clang 23 with no CMake, no standard C++ library runtime bloat, and no third-party dependencies.

## Screenshots

| Light theme | Dark theme |
| --- | --- |
| ![Light theme](https://raw.githubusercontent.com/megashrieks/inkwell-editor/assets/editor-light.png) | ![Dark theme](https://raw.githubusercontent.com/megashrieks/inkwell-editor/assets/editor-dark.png) |

| Slash commands (`/`) | Mentions (`@`) |
| --- | --- |
| ![Slash commands](https://raw.githubusercontent.com/megashrieks/inkwell-editor/assets/slash-light.png) | ![Mentions](https://raw.githubusercontent.com/megashrieks/inkwell-editor/assets/mention-dark.png) |

| Find and replace | Document outline |
| --- | --- |
| ![Find and replace](https://raw.githubusercontent.com/megashrieks/inkwell-editor/assets/find-dark.png) | ![Document outline](https://raw.githubusercontent.com/megashrieks/inkwell-editor/assets/outline-light.png) |

## CLI Usage

```text
editor [path] [--help] [--version]
```

Options:

- `[path]`: optional Markdown file to open on startup.
- `--help`, `-h`: print usage and exit.
- `--version`, `-v`: print version information and exit.

## Download

Prebuilt standalone binaries for Windows (x64), Linux (x64), and macOS (arm64) are published on the [GitHub Releases](https://github.com/megashrieks/inkwell-editor/releases) page, together with `SHA256SUMS.txt`.

## Building from Source

Clone [megashrieks/inkwell](https://github.com/megashrieks/inkwell) (see the [documentation site](https://megashrieks.github.io/inkwell/)) at the commit pinned in `INKWELL_REV` into `deps/inkwell`, or set the `INKWELL_DIR` environment variable to an existing checkout:

```sh
git clone https://github.com/megashrieks/inkwell.git deps/inkwell
git -C deps/inkwell checkout "$(cat INKWELL_REV)"
```

Requirements:

- Clang 23+ (`clang-cl` on Windows, `clang++` on Linux and macOS)
- Windows: Visual Studio C++ build tools and Windows SDK (`fxc`, `rc`)
- Linux: X11, XKB, EGL, and OpenGL development headers
- macOS: Xcode Command Line Tools (`metal` and `metallib`)

### Windows

```bat
build.bat release
build.bat release tests
build.bat debug
build.bat debug tests
```

### Linux and macOS

```sh
./build.sh release
./build.sh release tests
./build.sh debug
./build.sh debug tests
```

Release binaries are written to `build/release/editor.exe` (Windows) or `build/release/editor` (Linux/macOS). Test binaries are built only when explicitly requested and placed under `build/tests/<config>/`.

## License

MIT. See [LICENSE](LICENSE).
