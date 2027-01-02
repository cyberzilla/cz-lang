# Cz-lang Standard Library Reference (`std/*.cz` — **83** Embedded Modules)

All **83** `std/*.cz` modules are embedded directly inside `build\cz.exe` via `src/driver/embedded_std.h` (comment-stripped by `scripts/gen_embedded_std.ps1`). Under `--opt=1`, `ir_shake_unused()` tree-shakes unreachable functions, globals, externs, and strings.

> **Note:** `docs/STDLIB.md` still reflects an older count of `73` modules. This list reflects the actual `83` files on disk in `std/*.cz`.

---

## Category Summary (`83` Total)

| Category | Count | Modules |
| :--- | ---: | :--- |
| 1. Core, Collections, Threads & Scheduler | 16 | `arena`, `encoding`, `fmt`, `fs`, `map`, `math`, `mem`, `result`, `sched`, `simd`, `strbuf`, `sync`, `sys`, `thread`, `time`, `vec` |
| 2. UI, Dialog, COM/Desktop, WebView, Image & Data | 18 | `barcode`, `com`, `compress`, `csv`, `czml`, `desktop`, `dialog`, `html_lite`, `image`, `img_cache`, `jpeg`, `json`, `matrix2d`, `regex`, `sqlite`, `toml`, `ui`, `webview` |
| 3. Android Native, JNI & Host UI | 3 | `android_native`, `android_ui`, `jni` |
| 4. Networking, Web & ORM | 8 | `http`, `mqtt`, `net`, `orm`, `tls`, `tls13`, `web`, `ws` |
| 5. Cryptography, PKI, PQC & Web3 | 12 | `aead`, `crypto`, `csprng`, `ed25519`, `pqc`, `rsa_p256`, `secp256k1`, `u256`, `wallet`, `web3`, `x25519`, `x509` |
| 6. Hardware & IoT | 11 | `biometric`, `bt`, `camera`, `device`, `gpio`, `i2c`, `printer`, `serial`, `spi`, `usb`, `wifi` |
| 7. Codecs & Archive Compression | 15 | `brotli`, `brotli_dict`, `bzip2`, `codec_common`, `deflate`, `lzma2`, `ppmd7`, `ppmd8`, `rar1`, `rar2`, `rar3`, `rar5`, `rar_common`, `xxh64`, `zstd` |

---

## 1. Core, Collections, Threads & Scheduler (`16`)

- `std.sys` — `print`, `println`, `sys_alloc`, `sys_free`, `sys_free_sized`, `sys_ticks`, `sys_exit`.
- `std.mem` — word-chunked `u64` `mem_copy`, `mem_set`, `mem_eq`, `mem_cmp`, overlap-safe `mem_move`, SWAR `mem_find_byte`.
- `std.arena` — overflow-safe linear bump allocator (`arena_init`, `arena_align_up`, `arena_alloc`, `arena_alloc_zero`, `arena_mark`, `arena_rewind`, `arena_reset`, `arena_used`, `arena_remaining`).
- `std.strbuf` — zero-alloc string/int/hex builder (`strbuf_init`, `strbuf_clear`, `strbuf_push_byte`, `strbuf_push_str`, `strbuf_push_bytes`, `strbuf_push_u64`, `strbuf_push_i64`, `strbuf_push_hex_u8`, `strbuf_eq`).
- `std.fmt` — `fmt_byte_at`, `str_eq`, `str_starts_with`, `str_find_byte`, `parse_i64`, `fmt_hex_nibble`, `fmt_u32_hex`.
- `std.math` — `abs_i64`, `min_i64`, `max_i64`, `clamp_i64`, `abs_f64`, `min_f64`, `max_f64`, `clamp_f64`, `sqrt_f64`, `pow_i64`, `gcd_i64`, `lerp_f64`.
- `std.time` — `time_now_ms`, `time_now_us`, `time_sleep_ms`.
- `std.fs` — cross-OS UTF-8 file I/O (`fs_write_all`, `fs_read_into`, `fs_exists`, `fs_append`, `fs_delete`, `fs_mkdir`, `fs_file_size`).
- `std.encoding` — hex, Base64, Base58/Base58Check, Bech32/Bech32m (`hex_*`, `base64_*`, `base58_*`, `base58check_*`, `bech32_encode_segwit`).
- `std.result` — concrete structs `ResultI64`, `OptionI64`, `ResultPtr` (`res_ok_*`, `res_err_*`, `res_is_ok_*`, `res_unwrap_or_*`, `opt_some_i64`, `opt_none_i64`, `opt_unwrap_or_i64`).
- `std.vec` — caller-buffered `VecI64`, `VecU8` (`vec_i64_*`, `vec_u8_*`, `swap_remove`, `contains`, `push_bytes`).
- `std.map` — open-addressing FNV-1a hash maps `MapU64`, `MapStr` (`init`, `set`, `get`, `get_or`, `has`, `del`, `clear`).
- `std.sched` — zero-alloc cooperative event loop & ring channel (`SchedLoop`, `SchedTask`, `SchedChanI64`: `sched_loop_init`, `sched_spawn`, `sched_spawn_after_ms`, `sched_spawn_interval_ms`, `sched_wait_fd`, `sched_wake_fd`, `sched_next_ready`, `sched_complete`, `sched_cancel`, `sched_chan_*`).
- `std.simd` — `simd_dot_f32`/`simd_dot_f64` lowered to real **SSE2 (`x86_64`)** and **NEON (`aarch64`)** kernels (`hw_dot_f32`, `hw_dot_f64`, plus `hw_blend_premul` used by `std.image`), 8-byte SWAR `simd_find_byte3`, plus scalar structs `F32x4`/`F64x2`/`I32x4`.
- `std.sync` — atomic `SpinLock` and bounded `ChanI64` (`atomic_cas_i32`/`atomic_store_i32`).
- `std.thread` — OS threads (`CreateThread` / `pthread_create` + `Once`, `Mutex`, `RwLock`) paired with `fn_addr()`.

## 2. UI, Dialog, COM/Desktop, WebView, Image & Data (`18`)

- `std.czml` — CZML v1 binary display-list protocol (`CzmlEncoder`/`CzmlPage`), zero-trust streaming arena decoder (`czml_decode`, XXH64 checksum + bounds + zlib), spatial Y-bucket hit-testing (`czml_hit_test`), 0-ms local Micro-Action VM (`czml_exec_action`), delta patcher (`czml_apply_patch`), duplex frame builders (`czml_msg_build_*`), and software compositor (`czml_paint_page` over `std.image`/`std.jpeg`/`std.img_cache`).
- `std.html_lite` — offline pure-Cz HTML subset → CZML v1 transcoder (`html_lite_to_czml`): headings `h1..h3`, `p`/`div`/`li`/`a`/`button`/`input`/`video`/`hr`/`br`, entity decoding, and word-wrapped flow layout sharing the exact same renderer as the proxy.

- `std.ui` — theme constants & layout helpers (`ui_default_window_size`, `ui_default_padding`, `ui_clamp_dim`).
- `std.com` — pure-Cz COM vtable helpers (`Guid`, `HRESULT`, `iid_iunknown`, `iid_iclassfactory`, `com_vtbl_slot`, `com_query_interface`, `com_add_ref`, `com_release`) + Windows `ole32`/`advapi32`/`shell32` (`CoInitializeEx`, `CoCreateInstance`, `com_reg_inproc_hkcu`, `com_unreg_clsid_hkcu`, `com_notify_assoc_changed`).
- `std.desktop` — `desktop_open`, `desktop_reveal`, `android_log_info` (`__android_log_write` via `liblog.so`).
- `std.dialog` — `dlg_msgbox`, `dlg_info`, `dlg_confirm`, `dlg_open_file`, `dlg_save_file` (`MessageBoxW`/`comdlg32.dll` on Windows).
- `std.webview` — Edge WebView2 (Windows) & multiarch `libwebkit2gtk-4.1`/`4.0` (Linux) discovery + loopback HTTP IPC (`wv_backend_kind`, `wv_is_available`, `wv_open_url`, `wv_open_html`, `wv_bridge_*`).
- `std.json` — zero-alloc depth-aware reader (`json_find_key_val_pos`, `json_get_i64`, `json_get_bool`, `json_copy_str`).
- `std.sqlite` — parameterized SQLite3 (`winsqlite3` / `libsqlite3.so.0`: `sql_open`, `sql_prepare`, `sql_bind_*`, `sql_step`, `sql_col_*`, `sql_finalize`).
- `std.barcode` — 1D barcodes (Code 128B, Code 39, EAN-13, UPC-A, EAN-8, ITF-14, Codabar) + SVG + decode.
- `std.matrix2d` — QR v1..6, DataMatrix, Compact Aztec encode/decode + SVG + ESC/POS raster.
- `std.regex` — backtracking-free NFA regex (`regex_match`, `regex_full_match`, ReDoS-safe).
- `std.csv` — RFC 4180 zero-alloc `csv_next_field`, `csv_write_field`.
- `std.toml` — section-aware `toml_get_str`, `toml_get_i64`.
- `std.compress` — `adler32`, `rle_*`, stored `zlib_store_*`, stored `gzip_store_*`.
- `std.image` — `ImgSurface` (`RGBA8`/`BGRA8`/`ARGB8_PREMUL`/`RGBA8_PREMUL`), clipped `img_clear`/`img_fill_rect`/`img_fill_rounded_rect`/`img_blit_opaque`/SIMD `img_blit_alpha`, `img_convert_fmt`, fixed-point 16.16 `img_resize_nearest`/`img_resize_bilinear`/`img_resize_box_downscale`, **full PNG decoder** (Gray/RGB/Indexed+`tRNS`/GrayA/RGBA, 1–16-bit, all 5 filters), **unlimited compressed PNG encoder** (`image_encode_png_rgba_full`), BMP 24/32-bit bottom-up/top-down decode, PPM `P6`.
- `std.jpeg` — baseline sequential DCT (SOF0) JPEG decoder (Gray, 4:4:4, 4:2:2, 1×2, 4:2:0 with `libjpeg`-compatible 1:3 triangle chroma upsampling, DRI restart, 8-bit fast Huffman LUT, Loeffler integer IDCT, direct RGBA8/BGRA8 output via `image_decode_jpeg_fmt`/`image_decode_jpeg_rgba`).
- `std.img_cache` — content-addressed (`std.xxh64`) LRU image cache with strict byte cap and pin/unpin protection (`img_cache_init`, `img_cache_get`, `img_cache_put`, `img_cache_pin`, `img_cache_unpin`, `img_cache_clear`).

## 3. Android Native, JNI & Host UI (`3` — added after `docs/STDLIB.md`)

- `std.jni` — Pure-Cz LP64 `JNINativeInterface` wrapper (zero NDK, zero C glue): `jni_vfn`, `jval_obj`/`i32`/`i64`/`bool`/`f32`, `jni_exc_check`/`clear`, `jni_push_frame`/`pop_frame`, `jni_global_ref`/`del_global`/`del_local`, `jni_find_class`, `jni_obj_class`, `jni_method`/`static_method`, `jni_new_obj`, `jni_call_*`, `jni_call_static_*`, `jni_new_str`/`jni_new_str_z`/`jni_copy_str`, `jni_new_int_array`/`float_array`.
- `std.android_ui` — Pure-Cz Android Native UI SDK over `std.jni` + embedded `com.czlang.host.CzActivity`:
  - Events: `AU_EVT_CLICK` (1), `SEEK` (2), `CHECK` (3), `DIALOG_POS/NEU/NEG` (4–6), `SINGLE_ITEM` (7), `WEB_FINISHED` (8), `WEB_DOWNLOAD` (9).
  - Context: `AuCtx`, `au_init`, `au_destroy`, `au_dp`, `au_set_content_view`.
  - Classic widget builders: `au_linear`, `au_scroll`, `au_hscroll`, `au_view`, `au_text`, `au_button`, `au_edit`, `au_seek`, `au_check`, `au_create_frame`, `au_create_surface`, `au_create_touch`.
  - **Universal `.czi` v2 bridge:** `au_czi_load(&ctx)` (returns root `View` inflated from `czCziSpec()`), `au_czi_view(&ctx, "id")` (fetches `View` by `.czi` `id:` — use `"id:body"` for inner container of `scroll`/`hscroll`/`card`/`drawer`).
  - Cached/lifecycle helpers: `au_set_vis_cached`, `au_set_insets_pad`, `au_set_seek` (sets progress without re-firing user seek), `au_enable_lifecycle_cb`, `au_fg_start`/`au_fg_update`/`au_fg_stop`, `au_pick_doc`/`au_create_doc`/`au_open_content_fd`, `au_has_media_perm`/`au_req_media_perm`/`au_query_videos_jstr`, `au_extract_asset`/`au_internal_dir`, `au_enter_pip`, `au_set_orientation`/`au_set_immersive`.
- `std.android_native` — `#if target.os == "android"` zero-Java / zero-DEX `NativeActivity` + `EGL` + `GLESv2` (`libandroid.so`, `libEGL.so`, `libGLESv2.so`): `ANativeActivity`, `ANativeActivityCallbacks`, `CzEglState`, `cz_egl_init`, `cz_egl_clear_swap`, `cz_egl_destroy`.

## 4. Networking, Web & ORM (`8`)

- `std.net` — IPv4/IPv6 TCP/UDP + DNS A/AAAA (`net_tcp_*`, `net_udp_*`, `net_tcp6_*`, `net_udp6_*`, `net_dns_resolve_*`, `net_tcp_connect_host`).
- `std.http` — HTTP/1.1 client/server, redirects, chunked decoding (`http_build_get`, `http_post_json_*`, `http_decode_chunked`, `http_parse_req_line`, `http_send_response`).
- `std.tls` — OS-native HTTPS/TLS 1.2/1.3 (Windows SChannel / Linux OpenSSL `libssl.so.3`).
- `std.tls13` — **Pure-Cz RFC 8446 TLS 1.3 client** (zero OpenSSL/SChannel/Java bridge! Reuses `std.crypto`, `std.aead`, `std.x25519`, `std.ed25519`, `std.rsa_p256`, `std.csprng`, `std.x509`). Cipher suites: `0x1301` (`AES_128_GCM_SHA256`), `0x1302` (`AES_256_GCM_SHA384`), `0x1303` (`CHACHA20_POLY1305_SHA256`). Verify modes: `TLS13_VERIFY_NONE_INSECURE` (0), `PIN_SPKI` (1), `ED25519_CA` (2), `SYSTEM_CA` (3).
- `std.ws` — RFC 6455 WebSocket (`ws://` & `wss://`).
- `std.mqtt` — zero-alloc MQTT 3.1.1 client.
- `std.web` — HTTP route table (`:param`/`*`) & query parser.
- `std.orm` — parameterized SQL builders & PostgreSQL wire v3 encoders.

## 5. Cryptography, PKI, PQC & Web3 (`12`)

- `std.csprng` — OS CSPRNG (`BCryptGenRandom` on Windows; `getrandom`/urandom on Linux — on Android `minSdk 24`, prefer `/dev/urandom` directly rather than `getentropy`).
- `std.crypto` — CRC32, FNV-1a, SHA-1/256/512, SHA3-256, Keccak-256, SHAKE128/256, RIPEMD-160, BLAKE2b/2s/3, HMAC, HKDF, PBKDF2, scrypt, constant-time `ct_eq`.
- `std.aead` — ChaCha20/HChaCha20, Poly1305, ChaCha20-Poly1305, XChaCha20-Poly1305, AES-256-GCM.
- `std.x25519` — X25519 ECDH & BIP-340 Schnorr.
- `std.ed25519` — RFC 8032 Ed25519.
- `std.secp256k1` — RFC 6979 low-S ECDSA + recovery.
- `std.rsa_p256` — **Pure-Cz ECDSA P-256 (`secp256r1`) & RSA (PKCS#1 v1.5 / PSS up to 4096-bit) verification** (zero OpenSSL, zero heap allocs; reuses `std.u256` + `std.crypto`).
- `std.x509` — **Pure-Cz ASN.1/DER X.509 parser, PEM decoder, hostname matcher & full chain verifier** (Ed25519, ECDSA P-256/P-384, RSA PKCS#1 v1.5 & PSS; Windows ROOT & Android cacerts lookup).
- `std.pqc` — ML-KEM-768 (FIPS 203 / Kyber-768).
- `std.u256` — unsigned 256/512-bit math without `__int128`.
- `std.wallet` — BIP-39/32, ETH/BTC/SOL addresses.
- `std.web3` — `[experimental for live RPC]` RLP/ABI/EIP-1559 signing (pure-Cz) + JSON-RPC helpers.

## 6. Hardware & IoT (`11` — mostly `[experimental: FFI binding]`)

- `std.device` (pure-Cz framing/endianness/checksum), `std.serial`, `std.gpio`, `std.i2c`, `std.spi`, `std.usb`, `std.bt`, `std.wifi`, `std.camera`, `std.printer` (ESC/POS, ESC/P, ZPL, TSPL pure-Cz encoders + TCP/spool/CUPS), `std.biometric`.

## 7. Codecs & Archive Compression (`15` — all pure-Cz)

- `std.codec_common`, `std.xxh64`, `std.deflate`, `std.bzip2`, `std.zstd`, `std.lzma2` (LZMA1/2), `std.brotli` (full RFC 7932 decoder + uncompressed encoder), `std.brotli_dict`, `std.ppmd7` (7-Zip PPMdH), `std.ppmd8` (PPMdI), `std.rar_common`, `std.rar1`, `std.rar2`, `std.rar3`, `std.rar5`.
