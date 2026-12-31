# Standard Library Reference (`std/*.cz` — 73 Embedded Modules)

All **73 `std/*.cz` modules** are embedded directly inside the compiler binary (`src/driver/embedded_std.h`, comment-stripped). No external stdlib files need to be shipped alongside the compiler, and whole-program *tree-shaking* (`ir_shake_unused()` under `--opt=1`) eliminates unreachable functions, globals, externs, and strings so `hello.cz` stays `<= 2 KB` (`--no-rsrc`).

All `73/73` modules compile across native targets (`win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86`, `linux-arm64`, plus `#if target.os == "android"` / `"macos"` guards where applicable).

---

## Category Summary (Total: `73` Modules)

| Category | Count | Modules |
| :--- | ---: | :--- |
| 1. Core, Collections, Threads & Scheduler | 16 | `arena`, `encoding`, `fmt`, `fs`, `map`, `math`, `mem`, `result`, `sched`, `simd`, `strbuf`, `sync`, `sys`, `thread`, `time`, `vec` |
| 2. UI, Dialog, COM/Desktop, WebView, Image & Data | 14 | `barcode`, `com`, `compress`, `csv`, `desktop`, `dialog`, `image`, `json`, `matrix2d`, `regex`, `sqlite`, `toml`, `ui`, `webview` |
| 3. Networking, Web & ORM | 7 | `http`, `mqtt`, `net`, `orm`, `tls`, `web`, `ws` |
| 4. Cryptography, PQC & Web3 | 10 | `aead`, `crypto`, `csprng`, `ed25519`, `pqc`, `secp256k1`, `u256`, `wallet`, `web3`, `x25519` |
| 5. Hardware & IoT | 11 | `biometric`, `bt`, `camera`, `device`, `gpio`, `i2c`, `printer`, `serial`, `spi`, `usb`, `wifi` |
| 6. Codecs & Archive Compression | 15 | `brotli`, `brotli_dict`, `bzip2`, `codec_common`, `deflate`, `lzma2`, `ppmd7`, `ppmd8`, `rar1`, `rar2`, `rar3`, `rar5`, `rar_common`, `xxh64`, `zstd` |

### Stability Tiers

- **`[stable: pure-Cz]`** — Zero OS/DLL dependencies; verified deterministically across CI targets (including `win-x64`, `win-x86`, `linux-x64`, `linux-x86`, `linux-arm64`, and where applicable `wasm32`).
- **`[stable: OS-native FFI]`** — Calls built-in OS libraries (`kernel32`/`ws2_32`/`winhttp`/`secur32`/`winsqlite3`/`comdlg32` or Linux raw syscalls/`libssl.so.3`/`libsqlite3.so.0`); live-verified in CI.
- **`[experimental: FFI binding]`** — Compiles cleanly across targets, but requires physical peripheral hardware, vendor runtime drivers, or external daemon/endpoints not yet live-verified in local CI.

---

## 1. Core, Collections, Threads & Scheduler (`16` Modules)

| Module | Status | Key Functions / Purpose |
| :--- | :--- | :--- |
| `std.sys` | `[stable: OS-native FFI]` | Console output (`print`, `println`), OS allocation (`sys_alloc`, `sys_free`, `sys_free_sized`), ticks (`sys_ticks`), exit (`sys_exit`). |
| `std.mem` | `[stable: pure-Cz]` | Zero-dependency low-level byte memory operations (`mem_copy`, `mem_set`, `mem_eq`). |
| `std.arena` | `[stable: pure-Cz]` | Linear bump allocator over caller-owned buffers (`arena_init`, `arena_align_up`, `arena_alloc`, `arena_reset`, `arena_remaining`). |
| `std.strbuf` | `[stable: pure-Cz]` | Zero-allocation string & number/hex builder (`strbuf_init`, `strbuf_clear`, `strbuf_push_byte`, `strbuf_push_str`, `strbuf_push_bytes`, `strbuf_push_u64`, `strbuf_push_i64`, `strbuf_push_hex_u8`, `strbuf_eq`). |
| `std.fmt` | `[stable: pure-Cz]` | String comparison & number parsing utilities (`fmt_byte_at`, `str_eq`, `str_starts_with`, `str_find_byte`, `parse_i64`, `fmt_hex_nibble`, `fmt_u32_hex`). |
| `std.math` | `[stable: pure-Cz]` | Integer & `f64` math (`abs_i64`, `min_i64`, `max_i64`, `clamp_i64`, `abs_f64`, `min_f64`, `max_f64`, `clamp_f64`, `sqrt_f64`, `pow_i64`, `gcd_i64`, `lerp_f64`). |
| `std.time` | `[stable: OS-native FFI]` | Cross-OS monotonic clock & sleep (`time_now_ms`, `time_now_us`, `time_sleep_ms`). |
| `std.fs` | `[stable: OS-native FFI]` | Cross-OS UTF-8 file I/O (Win32 `*W` UTF-16 & raw Linux syscalls): `fs_write_all`, `fs_read_into`, `fs_exists`, `fs_append`, `fs_delete`, `fs_mkdir`, `fs_file_size`. |
| `std.encoding` | `[stable: pure-Cz]` | Hex, Base64, Base58/Base58Check, Bech32/Bech32m (BIP-173/BIP-350): `hex_nibble`, `hex_encode`, `hex_encode_0x`, `hex_decode`, `base64_encode`, `base64_decode`, `base58_encode`, `base58_decode`, `base58check_encode`, `base58check_decode`, `bech32_encode_segwit`. |
| `std.result` | `[stable: pure-Cz]` | Concrete struct-based error-handling wrappers (`ResultI64`, `OptionI64`, `ResultPtr`): `res_ok_i64`, `res_err_i64`, `res_is_ok_i64`, `res_is_err_i64`, `res_unwrap_or_i64`, `opt_some_i64`, `opt_none_i64`, `opt_unwrap_or_i64`, `res_ok_ptr`, `res_err_ptr`, `res_unwrap_or_ptr`. |
| `std.vec` | `[stable: pure-Cz]` | Bounded dynamic arrays backed by caller buffers (`VecI64`, `VecU8`): `vec_i64_init`, `vec_i64_clear`, `vec_i64_is_empty`, `vec_i64_is_full`, `vec_i64_push`, `vec_i64_pop`, `vec_i64_get`, `vec_i64_get_or`, `vec_i64_set`, `vec_i64_swap_remove`, `vec_i64_contains`, `vec_u8_init`, `vec_u8_clear`, `vec_u8_push`, `vec_u8_pop`, `vec_u8_get`, `vec_u8_push_bytes`. |
| `std.map` | `[stable: pure-Cz]` | Open-addressing hash map (FNV-1a + linear probing + tombstones: `MapU64`, `MapStr`): `map_u64_init`, `map_u64_set`, `map_u64_get`, `map_u64_get_or`, `map_u64_has`, `map_u64_del`, `map_u64_clear`, and `map_str_*` variants. |
| `std.sched` | `[stable: pure-Cz]` | Zero-allocation cooperative event loop & task scheduler across OSes + `wasm32` (`SchedLoop`, `SchedTask`, `SchedChanI64`): `sched_loop_init`, `sched_spawn`, `sched_spawn_after_ms`, `sched_spawn_interval_ms`, `sched_yield_step`, `sched_sleep_task`, `sched_wait_fd`, `sched_wake_fd`, `sched_complete`, `sched_cancel`, `sched_next_ready`, `sched_active_count`, `sched_nearest_wait_ms`, `sched_task_result`, `sched_chan_init`, `sched_chan_push`, `sched_chan_pop`, `sched_chan_select2`, `sched_chan_select3`, `sched_chan_is_empty`, `sched_chan_len`. |
| `std.simd` | `[stable: pure-Cz]` | Portable 128-bit vector lanes (`F32x4`, `F64x2`, `I32x4`): `f32x4_*`, `f64x2_*`, `i32x4_*`, `simd_dot_f64`, `simd_dot_f32`, `simd_find_byte3`. |
| `std.sync` | `[stable: pure-Cz]` | Hardware-atomic spinlock & bounded ring channel primitives (`SpinLock`, `ChanI64` backed by `atomic_cas_i32`/`atomic_store_i32` -> `lock cmpxchg`/`xchg`/`ldaxr`+`stlxr`): `spinlock_init`, `spinlock_try_lock`, `spinlock_lock`, `spinlock_unlock`, `chan_i64_init`, `chan_i64_send`, `chan_i64_recv`, `chan_i64_close`, `chan_i64_len`, `chan_i64_is_closed`. |
| `std.thread` | `[stable: OS-native FFI]` | Real OS threads (`CreateThread` / `WaitForSingleObject` on Windows; `pthread_create` / `pthread_join` / `sched_yield` via `libc.so.6` on Linux) + atomic `Once`, `Mutex`, and `RwLock`, paired with builtin `fn_addr(fn_name)`. |

### Example: Cooperative Scheduler (`std.sched`)
```cz
use std.sched

fn main() -> i32 {
    var empty = SchedTask { id: 0, kind: 0, status: 0, step: 0, wake_ms: 0, interval_ms: 0, wait_fd: -1, arg0: 0, arg1: 0, result: 0 }
    var pool: [4]SchedTask = [empty, empty, empty, empty]
    var lp = sched_loop_init(&pool[0], 4)
    var qbuf: [4]i64 = [0; 4]
    var ch = sched_chan_init(&qbuf[0], 4)

    let t1 = sched_spawn(&lp, 1, 10, 0)
    let t2 = sched_spawn_after_ms(&lp, 2, 100, 50, 20, 0)
    var cur = empty
    if sched_next_ready(&lp, 120, &cur) == t1 {
        sched_wait_fd(&lp, t1, 7, 1)
        sched_wake_fd(&lp, 7)
    }
    sched_chan_push(&ch, 99)
    sched_complete(&lp, t1, 42)
    sched_cancel(&lp, t2)
    return sched_active_count(&lp) // 0
}
```

---

## 2. UI, Dialog, COM/Desktop, WebView, Image & Data (`14` Modules)

| Module | Status | Key Functions / Purpose |
| :--- | :--- | :--- |
| `std.ui` | `[stable: pure-Cz]` | Theme constants, layout nodes, and dimension helpers (`ui_default_window_size`, `ui_default_padding`, `ui_clamp_dim`). |
| `std.com` | `[stable: pure-Cz + Windows FFI]` | Pure-Cz COM vtable helpers, `Guid`, `HRESULT` constants, `iid_iunknown`, `iid_iclassfactory`, `guid_format_braced`, `com_vtbl_slot`, `com_query_interface`, `com_add_ref`, `com_release` (via `fn_addr` + `call_ptr`), plus Windows `ole32.dll`/`advapi32.dll`/`shell32.dll` (`CoInitializeEx`, `CoCreateInstance`, `CoTaskMemAlloc`/`Free`, per-user `HKCU` `com_reg_inproc_hkcu`/`com_unreg_clsid_hkcu`, `com_notify_assoc_changed`). |
| `std.desktop` | `[stable: OS-native FFI]` | Cross-OS desktop shell integration: Windows `ShellExecuteA` (`desktop_open`, `desktop_reveal`), Linux shell-free `fork`+`execvp("xdg-open")`, Android `liblog.so` (`android_log_info` via `__android_log_write`), macOS stub. |
| `std.dialog` | `[stable: OS-native FFI]` | Native OS dialogs (Windows `MessageBoxW` + `comdlg32.dll` `OPENFILENAMEW`, safe Linux fallback): `dlg_msgbox`, `dlg_info`, `dlg_confirm`, `dlg_open_file`, `dlg_save_file`. |
| `std.webview` | `[stable: OS-native FFI]` | Cross-platform zero-CRT WebView runtime discovery (Windows Edge WebView2 Registry + `EmbeddedBrowserWebView.dll` / `WebView2Loader.dll` matching `czwebview.c`; Linux multiarch `libwebkit2gtk-4.1`/`4.0` zero-libc via `openat`; `wasm32` stub), app-window launcher, and two-way JS ↔ Cz-lang loopback HTTP IPC (`127.0.0.1`): `wv_backend_kind`, `wv_is_available`, `wv_runtime_version`, `wv_runtime_path`, `wv_write_temp_html`, `wv_open_url`, `wv_open_html`, `wv_bridge_start`, `wv_bridge_stop`, `wv_bridge_poll`, `wv_bridge_send_html`, `wv_bridge_reply_text`, `wv_bridge_reply_json`, `wv_bridge_js_helper`. |
| `std.json` | `[stable: pure-Cz]` | Zero-allocation depth-aware JSON reader (prevents nested key shadowing): `json_byte`, `json_is_ws`, `json_skip_string`, `json_key_matches`, `json_find_key_val_pos`, `json_get_i64`, `json_get_bool`, `json_copy_str`. |
| `std.sqlite` | `[stable: OS-native FFI]` | Cross-OS native SQLite3 wrapper with parameterized binding: `sql_open`, `sql_close`, `sql_exec`, `sql_prepare`, `sql_bind_i64`, `sql_bind_text`, `sql_step`, `sql_reset`, `sql_col_i64`, `sql_col_text`, `sql_col_str`, `sql_errmsg`, `sql_finalize`. |
| `std.barcode` | `[stable: pure-Cz]` | Pure 1D barcode encoder & decoder (Code 128 Set B, Code 39, EAN-13, UPC-A, EAN-8, ITF-14, Codabar) + SVG export: `barcode_code128b`, `barcode_code39`, `barcode_ean13`, `barcode_upca`, `barcode_ean8`, `barcode_itf14`, `barcode_codabar`, `barcode1d_to_svg`, `barcode_decode_code128b`, `barcode_decode_ean13`. |
| `std.matrix2d` | `[stable: pure-Cz]` | Pure 2D matrix encoder & decoder (QR Code ISO/IEC 18004 v1..6, DataMatrix, Compact Aztec) + SVG & ESC/POS raster: `qr_encode_m`, `qr_decode_m`, `datamatrix_encode`, `datamatrix_decode`, `aztec_compact_encode`, `aztec_compact_decode`, `matrix2d_to_svg`, `matrix2d_to_escpos_raster`. |
| `std.regex` | `[stable: pure-Cz]` | Backtracking-free NFA regex matcher (ReDoS-safe; literals, `.`, `^`, `$`, `?`, `*`, `+`, `\`, `[a-z]`, `[^0-9]`): `regex_match`, `regex_full_match`. |
| `std.csv` | `[stable: pure-Cz]` | RFC 4180 zero-allocation CSV reader & writer: `csv_next_field`, `csv_write_field`. |
| `std.toml` | `[stable: pure-Cz]` | Minimal section-aware TOML reader: `toml_get_str`, `toml_get_i64`. |
| `std.compress` | `[stable: pure-Cz]` | Adler-32, CRC-32, RLE compression, RFC 1950 zlib stored encode/decode, and RFC 1952 gzip stored encode/decode: `adler32`, `rle_compress`, `rle_decompress`, `zlib_store_encode`, `zlib_store_decode`, `gzip_store_encode`, `gzip_store_decode`. |
| `std.image` | `[stable: pure-Cz]` | Pure PNG (RGBA stored zlib) encode, BMP (RGB 24-bit) encode/decode, PPM (`P6`) encode/decode, and nearest-neighbor RGB resize: `image_encode_png_rgba`, `image_encode_bmp_rgb`, `image_decode_bmp_rgb`, `image_encode_ppm_rgb`, `image_decode_ppm_rgb`, `image_resize_nearest_rgb`. |

---

## 3. Networking, Web & ORM (`7` Modules)

| Module | Status | Key Functions / Purpose |
| :--- | :--- | :--- |
| `std.net` | `[stable: OS-native FFI]` | Cross-OS **IPv4 & IPv6** TCP/UDP sockets + DNS A/AAAA resolver (`ws2_32.dll` / raw Linux syscalls): `net_init`, `net_tcp_open`, `net_tcp_connect`, `net_tcp_listen`, `net_tcp_accept`, `net_tcp_send`, `net_tcp_recv`, `net_tcp_close`, `net_set_timeout_ms`, `net_udp_*`, `net_tcp6_*` & `net_udp6_*` variants, `net_dns_resolve_via`, `net_dns_resolve_aaaa_via`, `net_resolve_host_ip`, `net_tcp_connect_host`. |
| `std.http` | `[stable: OS-native FFI]` | Zero-allocation HTTP/1.1 client & server (IPv4, IPv6, timeouts, redirects, *chunked* transfer encoding): `http_build_get`, `http_build_post_json`, `http_get_ipv4`, `http_get_ipv6`, `http_get_ipv4_follow`, `http_post_json_ipv4`, `http_post_json_ipv6`, `http_status_code`, `http_body_offset`, `http_find_header_val`, `http_content_length`, `http_is_chunked`, `http_decode_chunked`, `http_parse_req_line`, `http_build_response`, `http_send_response`. |
| `std.tls` | `[stable: OS-native FFI]` | Native cross-OS HTTPS/TLS 1.2/1.3 client (Windows SChannel `secur32.dll` / WinHTTP; Linux OpenSSL `libssl.so.3` + `libcrypto.so.3` with hostname/IP verification & dynamic response buffer): `tls_sc_open_host`, `tls_sc_open_ipv4`, `tls_sc_open_ipv6`, `tls_sc_write`, `tls_sc_read`, `tls_sc_close`, `tls_get`, `tls_get_body`, `tls_get_ex`, `tls_post_json`, `tls_post_json_ex`, `tls_ssl_open_fd`, `tls_ssl_write`, `tls_ssl_read`, `tls_ssl_close`. |
| `std.ws` | `[stable: OS-native FFI]` | RFC 6455 WebSocket client (`ws://` & `wss://`, IPv4/IPv6/auto-DNS, ping/pong): `ws_open_url`, `ws_open_ipv4`, `ws_open_ipv6`, `wss_open_host`, `wss_open_ipv4`, `wss_open_ipv6`, `ws_conn_send_text`, `ws_conn_send_binary`, `ws_conn_send_ping`, `ws_conn_recv`, `ws_conn_close`. |
| `std.mqtt` | `[stable: pure-Cz]` | Zero-allocation MQTT 3.1.1 client for IoT pub/sub (over `std.net`): `mqtt_connect`, `mqtt_publish`, `mqtt_subscribe`, `mqtt_ping`, `mqtt_disconnect`, `mqtt_parse_publish`. |
| `std.web` | `[stable: pure-Cz]` | HTTP route table with `:param`/`*` matching, query parser & response builder (`WebRoute`, `WebRouter`): `web_router_init`, `web_route_add`, `web_match_pattern`, `web_router_dispatch`, `web_query_get`, `web_build_response`. |
| `std.orm` | `[stable: pure-Cz]` | Parameterized SQL query builders, string escaping & PostgreSQL wire v3 message encoders: `orm_select_by_id`, `orm_insert_placeholders`, `orm_delete_by_id`, `orm_update_set_i64`, `orm_quote_sql_str`, `pg_encode_startup`, `pg_encode_query`. |

---

## 4. Cryptography, Post-Quantum & Web3 (`10` Modules)

| Module | Status | Key Functions / Purpose |
| :--- | :--- | :--- |
| `std.csprng` | `[stable: OS-native FFI]` | OS cryptographic random generator (`BCryptGenRandom` Win7–11, `getrandom`/urandom Linux): `csprng_bytes`, `csprng_u64`. |
| `std.crypto` | `[stable: pure-Cz]` | Pure hashes & KDFs: `crc32_ieee`, `fnv1a_64`, `sha1_hash`, `sha256_hash` (+ streaming `init`/`update`/`final`), `sha512_hash`, `sha3_256_hash`, `keccak256_hash`, `shake128_hash`, `shake256_hash`, `ripemd160_hash`, `hash160`, `blake2b_hash`, `blake2s_hash`, `blake3_hash`, `hmac_sha256`, `hmac_sha512`, `hkdf_sha256`, `hkdf_sha512`, `pbkdf2_hmac_sha256`, `pbkdf2_hmac_sha512_64`, `scrypt_derive`, `ct_eq` (constant-time comparison). |
| `std.aead` | `[stable: pure-Cz]` | Pure authenticated encryption: `chacha20_xor`, `hchacha20`, `poly1305_mac`, `chacha20_poly1305_encrypt`/`decrypt`, `xchacha20_poly1305_encrypt`/`decrypt`, `aes256_encrypt_block`, `aes256_gcm_encrypt`/`decrypt`. |
| `std.x25519` | `[stable: pure-Cz]` | X25519 ECDH (RFC 7748) & BIP-340 Schnorr (Bitcoin Taproot): `x25519_scalarmult`, `x25519_pubkey`, `bip340_pubkey_x`, `bip340_schnorr_sign`, `bip340_schnorr_verify`. |
| `std.ed25519` | `[stable: pure-Cz]` | Pure Ed25519 (RFC 8032) for Solana & modern signatures: `ed25519_pubkey`, `ed25519_sign`, `ed25519_verify`. |
| `std.secp256k1` | `[stable: pure-Cz]` | secp256k1 curve + deterministic RFC 6979 low-S BIP-62 ECDSA + recovery: `secp_pubkey_from_priv`, `secp_encode_compressed`, `secp_encode_uncompressed`, `secp_sign`, `secp_verify`, `secp_recover`. |
| `std.pqc` | `[stable: pure-Cz]` | Pure post-quantum cryptography **ML-KEM-768** (FIPS 203 / Kyber-768, `.rodata` `mlk_zeta` table): `mlkem768_keygen`, `mlkem768_encaps`, `mlkem768_decaps`. |
| `std.u256` | `[stable: pure-Cz]` | Unsigned 256-bit & 512-bit arithmetic without `__int128`: `u256_from_be`/`to_be`, `u256_from_le`/`to_le`, `u256_add`, `u256_sub`, `u256_mul_wide`, `u256_mod_add`, `u256_mod_sub`, `u256_mod_mul`, `u256_mod_pow`, `u256_mod_inv_prime`, `u512_mod_u256`. |
| `std.wallet` | `[stable: pure-Cz]` | BIP-39/BIP-32 derivation & address formatting: `bip39_mnemonic_to_seed`, `bip32_master`, `bip32_derive_child`, `eth_address_from_priv`, `eth_address_eip55`, `btc_p2pkh_address`, `btc_p2wpkh_address`, `sol_address_from_seed`. |
| `std.web3` | `[experimental: FFI binding]` | RLP/ABI/EIP-1559 signing are pure-Cz (`stable`), while live public mainnet RPC calls have not been CI-tested: `rlp_encode_*`, `abi_selector`, `abi_erc20_transfer`, `abi_erc20_balance_of`, `abi_decode_*`, `abi_encode_*`, `eth_sign_eip1559_tx`, `eth_personal_sign_hash`, `rpc_build_request`, `rpc_call_http_ipv4`/`ipv6`, `rpc_call_https_ipv4`/`ipv6`, `rpc_call_url_json`, `ws_rpc_subscribe`, `eth_rpc_block_number_http`, `sol_rpc_get_slot_http`, `btc_rpc_block_count_http`. |

---

## 5. Hardware & IoT (`11` Modules)

| Module | Status | Key Functions / Purpose |
| :--- | :--- | :--- |
| `std.device` | `[stable: pure-Cz]` | Binary framing, endianness, and checksum helpers for serial/USB protocols (`read_u16_le`, `read_u16_be`, `xor_checksum`). |
| `std.serial` | `[experimental: FFI binding]` | UART / RS-232 / USB-CDC (Win32 DCB & Linux termios; not live-tested on physical UART): `serial_open`, `serial_read`, `serial_read_line`, `serial_write`, `serial_close`, `serial_baud_code`. |
| `std.gpio` | `[experimental: FFI binding]` | Linux GPIO chardev ioctl v1, PWM & ADC sysfs (SBC/RPi/ARM64; not live-tested on physical GPIO): `gpio_chip_open`, `gpio_chip_close`, `gpio_chip_lines`, `gpio_request_line`, `gpio_write`, `gpio_read`, `pwm_write_u64`, `adc_read_raw`. |
| `std.i2c` | `[experimental: FFI binding]` | Linux I2C bus (`/dev/i2c-*`; not live-tested on physical hardware): `i2c_open`, `i2c_set_addr`, `i2c_write`, `i2c_read`, `i2c_write_reg`, `i2c_read_reg`, `i2c_read_u16_be`, `i2c_close`. |
| `std.spi` | `[experimental: FFI binding]` | Linux full-duplex SPI bus (`/dev/spidev*.*`; not live-tested on physical hardware): `spi_open`, `spi_transfer`, `spi_close`. |
| `std.usb` | `[experimental: FFI binding]` | Raw USB & HID access (WinUSB/HID & `libusb-1.0`; not live-tested on physical USB): `hid_decode_keycode`, `usb_hid_available`, `usb_device_count`. |
| `std.bt` | `[experimental: FFI binding]` | Bluetooth Classic / BLE HCI & RFCOMM + beacon AD-structure parser (AD parser is pure-Cz; radios not live-tested): `bt_parse_ad_field`, `bt_radio_present`, `bt_open_hci_raw`, `bt_open_rfcomm`, `bt_close`. |
| `std.wifi` | `[experimental: FFI binding]` | WiFi / network interface inspection (`wlanapi`/`iphlpapi` Windows, `/proc/net` Linux): `wifi_service_ready`, `wifi_iface_count`, `net_best_iface_index`, `wifi_read_proc_wireless`, `net_read_proc_dev`. |
| `std.camera` | `[experimental: FFI binding]` | Cross-OS camera capture (Linux V4L2 `/dev/video*` & Windows Media Foundation; not live-tested on physical camera): `cam_open_v4l2`, `cam_query_cap`, `cam_set_format`, `cam_stream_on`, `cam_stream_off`, `cam_close`, `cam_mf_init`, `cam_mf_shutdown`. |
| `std.printer` | `[experimental: FFI binding]` | Thermal **ESC/POS**, dot-matrix **ESC/P**, label **ZPL** & **TSPL** encoders (pure-Cz) + TCP 9100 / `winspool.drv` / CUPS transport (not live-tested on physical printers): `escpos_*`, `escp_*`, `zpl_*`, `tspl_*`, `printer_send_tcp_ipv4`, `printer_send_raw`, `printer_cups_print_file`. |
| `std.biometric` | `[experimental: FFI binding]` | Fingerprint readers & document scanners (WinBio/WIA Windows, libfprint/SANE Linux; not live-tested on physical devices): `bio_fingerprint_unit_count`, `scanner_com_init`, `scanner_sane_init`. |

---

## 6. Codecs & Archive Compression (`15` Modules)

| Module | Status | Key Functions / Purpose |
| :--- | :--- | :--- |
| `std.codec_common` | `[stable: pure-Cz]` | Shared bit-readers/writers, CRC/checksum helpers, and common codec buffer utilities. |
| `std.xxh64` | `[stable: pure-Cz]` | Pure XXH64 fast non-cryptographic 64-bit hash (used by Zstd frames & checksums). |
| `std.deflate` | `[stable: pure-Cz]` | Pure RFC 1951 DEFLATE encoder & decoder (stored, fixed Huffman, dynamic Huffman). |
| `std.bzip2` | `[stable: pure-Cz]` | Pure BZip2 (BWT + MTF + Huffman) encoder & decoder. |
| `std.zstd` | `[stable: pure-Cz]` | Pure Zstandard (RFC 8878) frame encoder & decoder. |
| `std.lzma2` | `[stable: pure-Cz]` | Pure LZMA1/LZMA2 range coder encoder & decoder with cumulative stream-position tracking and `reset_mode == 1` state reset across chunks. |
| `std.brotli` | `[stable: pure-Cz]` | Full RFC 7932 Brotli decoder (`WBITS` 10..24, 1/2-level Huffman, context maps, `kCmdLut`, `dist_rb`, LZ77, static dictionary + transforms) + uncompressed framing encoder. |
| `std.brotli_dict` | `[stable: pure-Cz]` | RFC 7932 static dictionary (122,784 B Base64), prefix/suffix table, 121 transforms, and 2,048-byte context LUT. |
| `std.ppmd7` | `[stable: pure-Cz]` | Pure 7-Zip PPMdH (PPMd7) range coder encoder & decoder (with `GlueFreeBlocks` + `RestartModel`). |
| `std.ppmd8` | `[stable: pure-Cz]` | Pure PPMd8 (PPMdI) range coder codec. |
| `std.rar_common` | `[stable: pure-Cz]` | Shared RAR decoder structures, bitstreams, and tables. |
| `std.rar1` / `rar2` / `rar3` / `rar5` | `[stable: pure-Cz]` | Pure-Cz RAR1.5, RAR2, RAR3, and RAR5 decompression handlers. |
