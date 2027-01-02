# Universal Declarative UI (`*.czi` v2) Reference

Grounded in `src/frontend/czi_parser.c`, `src/backend/direct_ui_layout.c`, `runtime/android/com/czlang/host/CzCziRenderer.java`, and `docs/UI_AND_CZI.md`.

Cz-lang separates **presentation** (`*.czi`, zero imperative code) from **behavior** (`*.cz`). The compiler lowers `*.czi` both to direct native desktop layouts (`PE64`/`PE32`/Linux X11 wire/Cairo) and to a serialized **tree spec** (`W|...`, `C/R/S/V/H/K/D|...`, `L|...`, `A|k=v|...`, `E`) consumed by `CzCziRenderer` on Android and the HTML/JS renderer on `wasm32`.

---

## 1. Strict Grammar Rules

- Top-level declarations must be `window Name(...) { ... }` or `component Name(...) { ... }`.
- Imperative keywords (`fn`, `let`, `var`, `if`, `match`, `while`, `for`, `return`, `use`, `state`, `on`, etc.) are **forbidden** inside `*.czi` (`error[CZ013]`).
  - **Exception:** `w: match` and `h: match` are explicitly allowed by `czi_parser.c`.
- Duplicate `id:` values inside the same `window`/`component` emit `error[CZ041]`.
- Color literals support:
  - `#RGB` → `0xFFRRGGBB`
  - `#RRGGBB` → `0xFFRRGGBB`
  - `#AARRGGBB` → `0xAARRGGBB`
- Escapes inside strings: `\n`, `\r`, `\t`, `\\`, `\"`, `\{`, `\}`.

---

## 2. Containers (`.czi` v2 Tree Spec Tags)

| Tag | `.czi` Kind | Purpose | Key Props |
| :---: | :--- | :--- | :--- |
| `C` | `column` | Vertical stack/linear container | `padding`, `gap`, `gravity` |
| `R` | `row` | Horizontal linear container | `padding`, `gap`, `gravity` |
| `S` | `stack` / `frame` | Overlapping `FrameLayout` (HUDs, video overlays, seekbar + canvas) | `padding`, `gravity` |
| `V` | `scroll` | Vertical `ScrollView` (inner body accessible as `"id:body"` on Android) | `scrollbar`, `padding` |
| `H` | `hscroll` | Horizontal `HorizontalScrollView` (filter chip strips) | `scrollbar`, `padding` |
| `K` | `card` | Styled card container | `bg`, `border`, `bw`, `radius`, `padding` |
| `D` | `drawer` | Slide-over side drawer (default width `280dp`, hidden until toggled, `Gravity.END`) | `bg`, `w`, `gravity`, `visible` |

## 3. Leaf Widgets (`kind` 3..20)

| Kind ID | `.czi` Kind | Notes / Default Behavior |
| ---: | :--- | :--- |
| 3 | `label` | TextView (`text`, `size`, `bold` / `weight: bold`, `color`, `single_line`, `ellipsize`, `text_align`, `clickable`) |
| 4 | `button` | Clickable button (`all_caps: false` default on Android; `eid:` suppresses `warn[CZ104]`) |
| 5 | `input` | Single-line `EditText` (`text`, `hint`/`placeholder`, `input_type`) |
| 6 | `checkbox` | Boolean `CheckBox` (`checked: true/false`) |
| 7 | `progress` | Progress bar (`value`, `max` default 100) |
| 8 | `slider` | Interactive `SeekBar` (`value`, `max` default 100; Android filters `fromUser`!) |
| 9 | `textarea` | Multi-line text editor |
| 10 | `tab` | Tab bar (`\|`-separated `text: "A\|B\|C"`, `value` active index) |
| 11 | `list` | Selection list (`\|`-separated `text`, `value` selected index) |
| 12 | `table` | Data grid (`\|` cols, `\n` rows, `value` selected row) |
| 13 | `spacer` | Flexible gap (`flex: 1, h: 1` or fixed `w`/`h`) |
| 14 | `divider` | Thin separator line (default `h: 2`) |
| 15 | `spinner` | Dropdown (`items` or `text` `\|`-separated, `value` index) |
| 16 | `surface` | Android `SurfaceView` (video/GL target, routed via `eid:` → `czOnSurface`) |
| 17 | `canvas` | Custom draw overlay (e.g., timeline/segment bar stacked under `slider`) |
| 18 | `touch` | `CzTouchFrame` gesture/multi-touch capture (`eid:` → `czOnTouch`) |
| 19 | `webview` | Embedded `WebView` (`eid:`, optional `url`) |
| 20 | `view` | Generic blank `View` (dimmer/veil/backdrop) |

## 4. Universal `A|k=v` Attributes (`direct_ui_layout.c`)

Recognized and emitted into `A|wid=...|id=...|...` rows:

- **Identity/Events:** `id`, `eid` (numeric event ID for hybrid Android hosts)
- **Appearance:** `bg`, `border` (alias `stroke`), `bw`, `radius`, `alpha`, `scrim` (`"top"` or `"bottom"` gradient on Android), `bg_sel`
- **Spacing:** `padding`, `pad_l`, `pad_t`, `pad_r`, `pad_b`, `pad_h`, `pad_v`, `margin`, `m_l`, `m_t`, `m_r`, `m_b`
- **Sizing & Layout:** `w` (`match`/`wrap`/dp), `h` (`match`/`wrap`/dp), `min_w`, `min_h`, `flex` (float weight), `gravity`, `visible` (`bool`)
- **Text & Input:** `text`, `size`, `bold`/`weight: bold`, `color`, `single_line`, `ellipsize` (`"start"`, `"mid"`/`"middle"`, `"end"`), `text_align`, `hint` (alias `placeholder`), `input_type`, `all_caps`, `clickable`
- **Widget-specific:** `min`, `max`, `value`, `checked`, `scrollbar`, `items`, `url`
- **Window hints:** `immersive`, `keep_screen`, `orientation` (`"land"`/`"landscape"`, `"port"`/`"portrait"`, `"sensor_land"`, auto)

### Exact Android `CzCziRenderer` Enum Values

- `gravity` / `text_align`: `fill`, `center`, `center_v`, `center_h`, `top`, `bottom`, `start`, `end`, `top_center`, `bottom_end`, `bottom_start`, `bottom_center`
- `input_type`: `uri`, `number`, `password`, `num_pass` (default: class text)
- `dim` (`w`/`h`): `match` (`-1`), `wrap` (`-2`), or integer dp > 0

---

## 5. Window Styles & Frame Flags (Desktop)

```czi
window ToolWin(
    title: "Inspector",
    width: 320,
    height: 400,
    theme: dark,        // dark | light
    tick: 250,          // ms, min 16
    style: "tool",      // normal | fixed | fixed_dialog | dialog | resize_dialog | tool | frameless
    resize: false,
    minimize: false,
    maximize: false,
    close: false,       // Win32 grays SC_CLOSE & blocks Alt+F4; X11 ignores WM_DELETE_WINDOW
    topmost: true
) { ... }
```

- Linux `--ui=wire` (default, zero deps), `--ui=cairo` (anti-aliased `libX11`+`libcairo`), `--ui=auto` (Cairo with wire fallback).
- Linux GUI builds auto-generate `<out>.desktop` and `<out>.svg` unless `--no-rsrc` is passed.

---

## 6. Two Binding Patterns (`*.czi` + `*.cz`)

### A. Standalone Universal App (Windows, Linux, WASM32, `CzCziActivity` APK)
Do **not** define `fn main()`.

```cz
use ui "main.czi"

state count: i64 = 0

on Counter.load {
    Counter.lblStatus.text = "Ready"
}

on Counter.btnInc.click {
    count += 1
    Counter.lblCount.text = "Count: {count}"
}

on Counter.timer {
    // runs every `tick` ms
}
```

### B. Hybrid Android Native + `.czi` v2 (`CzActivity` — used by `examples/android_adm/` and `examples/cz_player/`)
1. Design full layout tree in `main.czi` with `id:` and `eid:` on interactive controls (buttons, sliders, tabs, surface, touch, webview).
2. In `jni_bridge.cz`: `use ui "main.czi"` and export `JNI_OnLoad` + `Java_com_czlang_host_CzActivity_czOn*`. (Compiler auto-exports `Java_com_czlang_host_CzActivity_czCziSpec` in `direct_elf_arm64.c`/`direct_elf_x64.c` with duplicate-symbol skipping.)
3. In `app_ui.cz`: call `let root = au_czi_load(&ui.au)` and grab dynamic view handles via `au_czi_view(&ui.au, "listBox")`. Use `au_set_vis_cached` to avoid redundant layout churn and `au_set_seek` so programmatic progress updates never fire seek loops.
4. Note for stacked overlays (e.g., `canvas` under `slider`): give `canvas` horizontal margin (`m_l: 16, m_r: 16, h: 8, gravity: center_v`) to align with Android `SeekBar` thumb inset.
5. Verify every `.czi` change headlessly:
   ```powershell
   .\build\cz.exe preview path\to\main.czi --headless-test
   ```
