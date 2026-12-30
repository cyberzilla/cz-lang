# Panduan Antarmuka Deklaratif (`*.czi`) & UI Native

Cz-lang memisahkan **tampilan** (`*.czi`, deklaratif murni tanpa logika imperatif) dari **perilaku** (`*.cz`, event handler & state). Antarmuka dirender langsung memakai **GDI+** anti-alias di Windows 7–11 dan **Cairo/X11** anti-alias (atau wire X11 *zero-dependency*) di Linux (`x64`, `x86`, `arm64`).

---

## 1. Aturan Dasar File `*.czi` & Binding ke `*.cz`

- Setiap aplikasi GUI memiliki tepat satu deklarasi `window NamaWindow(...) { ... }` di file `*.czi`.
- File `*.cz` memuatnya dengan `use ui "main.czi"`.
- **Penting:** jangan mendefinisikan `fn main()` di file GUI (`use ui`), karena pada mode `--direct` fungsi `main()` akan melewati `cz_ui_run()` dan jendela tidak muncul (`warn[CZ105]`).
- Kontrol interaktif tanpa handler `on` tetap berjalan sebagai *no-op* dan memicu peringatan `warn[CZ104]`.

## 2. Daftar Lengkap `13` Widget Deklaratif

| Widget | Fungsi | Properti Utama |
| :--- | :--- | :--- |
| `window` | Jendela root aplikasi | `title`, `width`, `height`, `theme`, `tick`, `style`, `resize`, `minimize`, `maximize`, `close`, `topmost` |
| `column` | Container vertikal | `padding`, `gap` |
| `row` | Container horizontal | `padding`, `gap` |
| `label` | Teks statis / dinamis | `id`, `text`, `size`, `bold` / `weight: "bold"`, `color` (`#RRGGBB`) |
| `button` | Tombol klik | `id`, `text` |
| `input` | Input teks satu baris | `id`, `text`, `placeholder` |
| `textarea` | Editor teks multi-baris + scrollbar | `id`, `text` |
| `checkbox` | Kotak centang | `id`, `text`, `checked` (`true`/`false`) |
| `progress` | Bilah progres (0–100) | `id`, `value` |
| `slider` | Slider nilai interaktif (0–100) | `id`, `value` |
| `tab` | Bar tab (item dipisah `\|`) | `id`, `text: "Umum\|Jaringan\|Log"`, `value` (indeks aktif) |
| `list` | Daftar pilihan (item dipisah `\|`) + scrollbar | `id`, `text: "A\|B\|C"`, `value` (indeks aktif) |
| `table` | Data grid ber-header (kolom `\|`, baris `\n`) + zebra striping + scrollbar | `id`, `text: "Nama\|Kota\nAni\|Jakarta\nBudi\|Bandung"`, `value` (indeks baris terpilih) |

### Tema & Warna
- `theme: dark` (default, palet Slate `#0F172A` / aksen biru `#2563EB`) atau `theme: light` (`#F8FAFC`).
- Seluruh token warna, radius sudut, tinggi baris, dan ukuran font disinkronkan dari satu sumber kebenaran `src/common/ui_theme.h` agar tampilan Windows dan Linux konsisten.

## 3. Gaya Title Bar, Jenis Window & Kontrol Min/Max/Close (`v7.4.0+`)

Properti berikut dapat dipasang pada deklarasi `window(...)`:

```czi
window ToolWin(
    title: "Inspector",
    width: 320,
    height: 400,
    style: "tool",       // jenis bingkai & title bar
    resize: false,       // override kemampuan ubah ukuran
    minimize: false,     // override tombol minimize
    maximize: false,     // override tombol maximize
    close: false,        // override tombol close (nonaktif + blokir Alt+F4 / WM_DELETE_WINDOW)
    topmost: true        // jendela selalu di atas
) { ... }
```

### Preset `style`

| Nilai `style` | Default `resize` | Default `minimize` | Default `maximize` | Default `close` | Pemetaan Windows | Pemetaan Linux X11 |
| :--- | :---: | :---: | :---: | :---: | :--- | :--- |
| `"normal"` (default) | ya | ya | ya | ya | `WS_OVERLAPPEDWINDOW` | Normal WM |
| `"fixed"` / `"fixed_dialog"` | tidak | ya | tidak | ya | `WS_CAPTION \| WS_SYSMENU \| WS_MINIMIZEBOX` (ikon title bar tetap tampil) | `_NET_WM_WINDOW_TYPE_DIALOG`, `WM_NORMAL_HINTS` min=max, Motif |
| `"dialog"` | tidak | tidak | tidak | ya | `WS_EX_DLGMODALFRAME` + fixed | `_NET_WM_WINDOW_TYPE_DIALOG`, `WM_NORMAL_HINTS` min=max, Motif |
| `"resize_dialog"` / `"sizable_dialog"` | ya | tidak | tidak | ya | `WS_EX_DLGMODALFRAME \| WS_THICKFRAME` | `_NET_WM_WINDOW_TYPE_DIALOG`, Motif |
| `"tool"` / `"toolbox"` | tidak | tidak | tidak | ya | `WS_EX_TOOLWINDOW` (caption ringkas) | `_NET_WM_WINDOW_TYPE_UTILITY`, `WM_NORMAL_HINTS` min=max, Motif |
| `"frameless"` / `"none"` | tidak | tidak | tidak | ya | `WS_POPUP` (tanpa border/caption) | Motif `decorations = 0` |

### Catatan Perilaku Per OS
- **Windows**:
  - `close: false` mengaktifkan `CS_NOCLOSE`, men-gray-out item `SC_CLOSE` (`EnableMenuItem(MF_GRAYED)` di `cz_ui_win.c` & `preview.c`), dan memblokir pesan `WM_CLOSE` (termasuk `Alt+F4`).
  - `AdjustWindowRectEx` menjaga agar area *client* tepat `width × height` untuk semua gaya window.
  - `WS_EX_DLGMODALFRAME` (`dialog`/`resize_dialog`) menyembunyikan ikon kecil di title bar mengikuti perilaku bawaan Win32; gunakan `fixed_dialog`/`fixed` bila ingin bingkai tetap sekaligus mempertahankan ikon title bar.
- **Linux (X11/XWayland)**:
  - Compiler dan `cz preview` mengirim `_MOTIF_WM_HINTS`, `WM_NORMAL_HINTS` (`PMinSize|PMaxSize` saat `resize: false`), `_NET_WM_WINDOW_TYPE`, dan `_NET_WM_STATE_ABOVE` (saat `topmost: true`), serta mengabaikan `WM_DELETE_WINDOW` saat `close: false`.
  - Efek visual akhir tombol Min/Max/Close dan `topmost` mengikuti kebijakan window manager desktop masing-masing (mis. WSLg Weston XWayland menghapus `_NET_WM_STATE` saat window di-map).

## 4. Event Handler & Manipulasi Widget

Event ditulis di file `*.cz`:

```cz
use ui "main.czi"

state count: i64 = 0

on MainWin.load {
    MainWin.lblStatus.text = "Aplikasi dimulai"
}

on MainWin.timer {
    // berjalan setiap `tick` ms (default 250 ms, minimal 16 ms)
}

on MainWin.btnInc.click {
    count += 1
    MainWin.lblStatus.text = "Hitungan: {count}"
    MainWin.bar.value = (count % 100) as i32
}

on MainWin.tblData.click {
    let row = MainWin.tblData.value
    MainWin.lblStatus.text = "Baris aktif: {row}"
}
```

## 5. Ikon Title Bar, Taskbar & Metadata Aplikasi (`v7.3.1+`)

- **Windows**:
  - Setiap build `--direct` menyematkan `.rsrc` berisi `RT_ICON` (32×32 ARGB badge biru safir `"CZ"` atau `.ico` kustom `--icon=`), `RT_GROUP_ICON`, `VS_VERSIONINFO`, dan manifest UAC `asInvoker` + Common Controls v6 + `PerMonitorV2` DPI + kompatibilitas Win 7–11.
  - Seluruh backend (`direct_pe64.c`, `direct_pe32.c`, `pal/win/cz_ui_win.c`, `cz preview`, `cz design`) memuat ikon id `1` ke `wc.hIcon`/`wc.hIconSm` **dan** mengirim `WM_SETICON` (`ICON_BIG` & `ICON_SMALL`) sehingga ikon tajam tampil di title bar maupun taskbar.
- **Linux**:
  - Jalur desktop (`--ui=cairo`, `--ui=auto`, `cz preview`, dan `cz design`) mengirim properti `_NET_WM_ICON` (32×32 ARGB, `CARDINAL`, ABI-safe LP64/ILP32) agar ikon tampil di title bar & panel window manager.
  - Build GUI Linux otomatis membuat file `<out>.desktop` dan `<out>.svg` di samping biner ELF (lewati dengan `--no-rsrc`).

## 6. Navigasi Keyboard, Clipboard & Scroll

| Fitur | Runtime Win32 (`cz_ui_win.c`) & `cz preview` | Inline `--direct` (`pe64`/`pe32`/Cairo) |
| :--- | :---: | :---: |
| `Tab` / `Shift+Tab` focus ring | Ya | `Tab` siklus fokus (`input`/`textarea`/`list`/`table`) |
| `Enter` / `Space` (button/checkbox) | Ya | — |
| `Left` / `Right` (slider/tab) | Ya | — |
| `Up` / `Down` (list/table) | Ya + auto-scroll | Ya (`pe64`) |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Ya (UTF-8 zero-CRT clipboard) | — |
| `Ctrl+Backspace` clear field | Ya | Ya (`pe64`/`pe32`) |
| `WM_MOUSEWHEEL` + thumb scrollbar | Ya (`list`/`table`/`textarea`) | — |

## 7. Mode Rendering Linux (`--ui=...`)

- `--ui=wire` (default): protokol wire X11 murni *zero-dependency* (`phnum=3`, tanpa butuh `libX11.so.6` atau `libcairo.so.2`).
- `--ui=cairo`: anti-alias penuh via `dlopen("libX11.so.6")` + `dlopen("libcairo.so.2")` (gagal keluar dengan kode `6` jika library tidak tersedia).
- `--ui=auto`: memakai Cairo bila tersedia, lalu fallback mulus ke `--ui=wire` jika tidak tersedia.

## 8. Live Preview & Visual Form Designer

- **`cz preview file.cz|file.czi|cz.toml`**: menjalankan logika di VM IR + FFI dinamis **tanpa compile ke `.exe`**, mendukung *auto hot-reload* / `F5` saat file berubah, dan `--headless-test` untuk verifikasi otomatis di CI.
- **`cz design file.czi`**: Visual Form Designer dua arah (drag reorder widget, panel inspector properti, Undo, `Ctrl+S` menulis balik ke `*.czi` bersih tanpa merusak struktur).
