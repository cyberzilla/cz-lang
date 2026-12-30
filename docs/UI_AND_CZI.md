# Declarative UI (`*.czi`) & Native Rendering Guide

Cz-lang separates **presentation** (`*.czi`, pure declarative layout with no imperative logic) from **behavior** (`*.cz`, event handlers and state). Interfaces render directly using anti-aliased **GDI+** on Windows 7–11 and anti-aliased **Cairo/X11** (or zero-dependency raw X11 wire protocol) on Linux (`x64`, `x86`, `arm64`).

---

## 1. Basic Rules & Binding `*.czi` to `*.cz`

- Each GUI application declares a single root `window WindowName(...) { ... }` in a `*.czi` file.
- The logic file imports it via `use ui "main.czi"`.
- **Important:** do **not** define `fn main()` in a GUI file (`use ui`). In `--direct` mode, `main()` bypasses `cz_ui_run()` and prevents the window from opening (`warn[CZ105]`).
- Interactive controls without an `on` handler remain valid no-ops and emit `warn[CZ104]`.

## 2. All `13` Declarative Widgets

| Widget | Purpose | Key Properties |
| :--- | :--- | :--- |
| `window` | Application root window | `title`, `width`, `height`, `theme`, `tick`, `style`, `resize`, `minimize`, `maximize`, `close`, `topmost` |
| `column` | Vertical flex container | `padding`, `gap` |
| `row` | Horizontal flex container | `padding`, `gap` |
| `label` | Static / dynamic text | `id`, `text`, `size`, `bold` / `weight: "bold"`, `color` (`#RRGGBB`) |
| `button` | Clickable button | `id`, `text` |
| `input` | Single-line text input | `id`, `text`, `placeholder` |
| `textarea` | Multi-line text editor + scrollbar | `id`, `text` |
| `checkbox` | Boolean checkbox | `id`, `text`, `checked` (`true`/`false`) |
| `progress` | Progress bar (0–100) | `id`, `value` |
| `slider` | Interactive value slider (0–100) | `id`, `value` |
| `tab` | Tab bar (`\|`-separated labels) | `id`, `text: "General\|Network\|Log"`, `value` (active index) |
| `list` | Selection list (`\|`-separated items) + scrollbar | `id`, `text: "A\|B\|C"`, `value` (selected index) |
| `table` | Data grid with header (`\|` cols, `\n` rows) + zebra striping + scrollbar | `id`, `text: "Name\|City\nAlice\|NYC\nBob\|Berlin"`, `value` (selected row index) |

### Themes & Colors
- `theme: dark` (default, Slate `#0F172A` palette / blue accent `#2563EB`) or `theme: light` (`#F8FAFC`).
- All color tokens, corner radii, row heights, and font sizes come from a single source of truth (`src/common/ui_theme.h`) to keep Windows and Linux visually consistent.

## 3. Title Bar Styles, Window Types & Min/Max/Close Controls (`v7.4.0+`)

The following properties can be set on `window(...)`:

```czi
window ToolWin(
    title: "Inspector",
    width: 320,
    height: 400,
    style: "tool",       // frame & title bar style
    resize: false,       // override resize capability
    minimize: false,     // override minimize button
    maximize: false,     // override maximize button
    close: false,        // override close button (disabled + blocks Alt+F4 / WM_DELETE_WINDOW)
    topmost: true        // keep window always on top
) { ... }
```

### `style` Presets

| `style` Value | Default `resize` | Default `minimize` | Default `maximize` | Default `close` | Windows Mapping | Linux X11 Mapping |
| :--- | :---: | :---: | :---: | :---: | :--- | :--- |
| `"normal"` (default) | yes | yes | yes | yes | `WS_OVERLAPPEDWINDOW` | Normal WM window |
| `"fixed"` / `"fixed_dialog"` | no | yes | no | yes | `WS_CAPTION \| WS_SYSMENU \| WS_MINIMIZEBOX` (keeps title bar icon) | `_NET_WM_WINDOW_TYPE_DIALOG`, `WM_NORMAL_HINTS` min=max, Motif |
| `"dialog"` | no | no | no | yes | `WS_EX_DLGMODALFRAME` + fixed | `_NET_WM_WINDOW_TYPE_DIALOG`, `WM_NORMAL_HINTS` min=max, Motif |
| `"resize_dialog"` / `"sizable_dialog"` | yes | no | no | yes | `WS_EX_DLGMODALFRAME \| WS_THICKFRAME` | `_NET_WM_WINDOW_TYPE_DIALOG`, Motif |
| `"tool"` / `"toolbox"` | no | no | no | yes | `WS_EX_TOOLWINDOW` (compact caption) | `_NET_WM_WINDOW_TYPE_UTILITY`, `WM_NORMAL_HINTS` min=max, Motif |
| `"frameless"` / `"none"` | no | no | no | yes | `WS_POPUP` (no border/caption) | Motif `decorations = 0` |

### OS-Specific Behavior Notes
- **Windows**:
  - `close: false` sets `CS_NOCLOSE`, grays out `SC_CLOSE` (`EnableMenuItem(MF_GRAYED)` in `cz_ui_win.c` & `preview.c`), and ignores `WM_CLOSE` (including `Alt+F4`).
  - `AdjustWindowRectEx` ensures the client area matches `width × height` across every window style.
  - Per Win32 convention, `WS_EX_DLGMODALFRAME` (`dialog`/`resize_dialog`) hides the small title bar icon; use `fixed_dialog`/`fixed` if you want a fixed frame that retains its title bar icon.
- **Linux (X11/XWayland)**:
  - Both compiled binaries and `cz preview` emit `_MOTIF_WM_HINTS`, `WM_NORMAL_HINTS` (`PMinSize|PMaxSize` when `resize: false`), `_NET_WM_WINDOW_TYPE`, and `_NET_WM_STATE_ABOVE` (when `topmost: true`), and ignore `WM_DELETE_WINDOW` when `close: false`.
  - Final visual enforcement of Min/Max/Close buttons and `topmost` depends on the desktop window manager (e.g., WSLg Weston XWayland clears `_NET_WM_STATE` on map).

## 4. Event Handlers & Widget Updates

Events are handled in the companion `*.cz` file:

```cz
use ui "main.czi"

state count: i64 = 0

on MainWin.load {
    MainWin.lblStatus.text = "Application started"
}

on MainWin.timer {
    // fires every `tick` ms (default 250 ms, minimum 16 ms)
}

on MainWin.btnInc.click {
    count += 1
    MainWin.lblStatus.text = "Count: {count}"
    MainWin.bar.value = (count % 100) as i32
}

on MainWin.tblData.click {
    let row = MainWin.tblData.value
    MainWin.lblStatus.text = "Active row: {row}"
}
```

## 5. Title Bar Icons, Taskbar Icons & App Metadata (`v7.3.1+`)

- **Windows**:
  - Every `--direct` build embeds `.rsrc` containing `RT_ICON` (32×32 ARGB sapphire `"CZ"` badge or custom `--icon=` `.ico`), `RT_GROUP_ICON`, `VS_VERSIONINFO`, and an `asInvoker` UAC + Common Controls v6 + `PerMonitorV2` DPI + Win 7–11 compatibility manifest.
  - All backends (`direct_pe64.c`, `direct_pe32.c`, `pal/win/cz_ui_win.c`, `cz preview`, `cz design`) load icon id `1` into `wc.hIcon`/`wc.hIconSm` **and** send `WM_SETICON` (`ICON_BIG` & `ICON_SMALL`) so sharp icons appear in both the title bar and taskbar.
- **Linux**:
  - Desktop rendering paths (`--ui=cairo`, `--ui=auto`, `cz preview`, and `cz design`) send `_NET_WM_ICON` (32×32 ARGB, `CARDINAL`, LP64/ILP32 ABI-safe) for window manager title bars and panels.
  - Linux GUI builds automatically generate `<out>.desktop` and `<out>.svg` alongside the ELF binary (suppress with `--no-rsrc`).

## 6. Keyboard Navigation, Clipboard & Scrolling

| Feature | Win32 Runtime (`cz_ui_win.c`) & `cz preview` | Inline `--direct` (`pe64`/`pe32`/Cairo) |
| :--- | :---: | :---: |
| `Tab` / `Shift+Tab` focus ring | Yes | `Tab` cycles focus (`input`/`textarea`/`list`/`table`) |
| `Enter` / `Space` (button/checkbox) | Yes | — |
| `Left` / `Right` (slider/tab) | Yes | — |
| `Up` / `Down` (list/table) | Yes + auto-scroll | Yes (`pe64`) |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Yes (UTF-8 zero-CRT clipboard) | — |
| `Ctrl+Backspace` clear field | Yes | Yes (`pe64`/`pe32`) |
| `WM_MOUSEWHEEL` + scrollbar thumb | Yes (`list`/`table`/`textarea`) | — |

## 7. Linux Rendering Modes (`--ui=...`)

- `--ui=wire` (default): pure zero-dependency X11 wire protocol (`phnum=3`, no `libX11.so.6` or `libcairo.so.2` required).
- `--ui=cairo`: full anti-aliased rendering via `dlopen("libX11.so.6")` + `dlopen("libcairo.so.2")` (exits with code `6` if unavailable).
- `--ui=auto`: uses Cairo when installed, falling back seamlessly to `--ui=wire`.

## 8. Live Preview & Visual Form Designer

- **`cz preview file.cz|file.czi|cz.toml`**: executes UI and logic in the IR VM with dynamic FFI **without compiling to `.exe`**, with *auto hot-reload* / `F5` on save and `--headless-test` for CI verification.
- **`cz design file.czi`**: two-way Visual Form Designer (drag reorder, property inspector, Undo, `Ctrl+S` writes cleanly back to `*.czi` without altering `*.cz`).
