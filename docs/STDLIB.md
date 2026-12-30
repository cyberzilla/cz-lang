# Referensi Standard Library (`std/*.cz` — 45 Modul Tertanam)

Seluruh **45 modul** `std/*.cz` tertanam langsung di dalam biner compiler (`src/driver/embedded_std.h`). Tidak ada file eksternal yang perlu disalin saat distribusi, dan optimasi *tree-shaking* (`ir_shake_unused()` pada `--opt=1`) membuang seluruh fungsi/global/extern/string yang tidak dipanggil sehingga biner `hello.cz` tetap `<= 2 KB` (`--no-rsrc`).

Seluruh modul `45/45` terverifikasi dapat diimpor bersamaan dalam satu program dan lulus kompilasi di keenam target native (`win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86`, `linux-arm64`).

---

## Ringkasan Kategori (Total: `45` Modul)

| Kategori | Jumlah | Modul |
| :--- | ---: | :--- |
| 1. Inti, Koleksi & Scheduler | 13 | `arena`, `encoding`, `fmt`, `fs`, `map`, `math`, `mem`, `result`, `sched`, `strbuf`, `sys`, `time`, `vec` |
| 2. UI, Dialog & Data | 6 | `barcode`, `dialog`, `json`, `matrix2d`, `sqlite`, `ui` |
| 3. Jaringan & Web | 5 | `http`, `mqtt`, `net`, `tls`, `ws` |
| 4. Kriptografi, PQC & Web3 | 10 | `aead`, `crypto`, `csprng`, `ed25519`, `pqc`, `secp256k1`, `u256`, `wallet`, `web3`, `x25519` |
| 5. Hardware & IoT | 11 | `biometric`, `bt`, `camera`, `device`, `gpio`, `i2c`, `printer`, `serial`, `spi`, `usb`, `wifi` |

---

## 1. Inti, Koleksi & Scheduler (`13` Modul)

| Modul | Fungsi / Peran Utama |
| :--- | :--- |
| `std.sys` | Output konsol (`print`, `println`), alokasi OS (`sys_alloc`, `sys_free`, `sys_free_sized`), tick (`sys_ticks`), keluar (`sys_exit`). |
| `std.mem` | Operasi memori byte tingkat rendah zero-dependency (`mem_copy`, `mem_set`, `mem_eq`). |
| `std.arena` | Linear bump allocator di atas buffer caller (`arena_init`, `arena_align_up`, `arena_alloc`, `arena_reset`, `arena_remaining`). |
| `std.strbuf` | Builder string & format angka/hex zero-allocation (`strbuf_init`, `strbuf_clear`, `strbuf_push_byte`, `strbuf_push_str`, `strbuf_push_bytes`, `strbuf_push_u64`, `strbuf_push_i64`, `strbuf_push_hex_u8`, `strbuf_eq`). |
| `std.fmt` | Utilitas perbandingan/parsing string & angka (`fmt_byte_at`, `str_eq`, `str_starts_with`, `str_find_byte`, `parse_i64`, `fmt_hex_nibble`, `fmt_u32_hex`). |
| `std.math` | Matematika integer & `f64` (`abs_i64`, `min_i64`, `max_i64`, `clamp_i64`, `abs_f64`, `min_f64`, `max_f64`, `clamp_f64`, `sqrt_f64`, `pow_i64`, `gcd_i64`, `lerp_f64`). |
| `std.time` | Waktu monotonik & sleep lintas OS (`time_now_ms`, `time_now_us`, `time_sleep_ms`). |
| `std.fs` | Baca/tulis file UTF-8 lintas OS (Win32 `*W` UTF-16 & Linux raw syscall): `fs_write_all`, `fs_read_into`, `fs_exists`, `fs_append`, `fs_delete`, `fs_mkdir`, `fs_file_size`. |
| `std.encoding` | Hex, Base64, Base58/Base58Check, Bech32/Bech32m (BIP-173/BIP-350): `hex_nibble`, `hex_encode`, `hex_encode_0x`, `hex_decode`, `base64_encode`, `base64_decode`, `base58_encode`, `base58_decode`, `base58check_encode`, `base58check_decode`, `bech32_encode_segwit`. |
| `std.result` | Wrapper struct konkret error-handling (`ResultI64`, `OptionI64`, `ResultPtr`): `res_ok_i64`, `res_err_i64`, `res_is_ok_i64`, `res_is_err_i64`, `res_unwrap_or_i64`, `opt_some_i64`, `opt_none_i64`, `opt_unwrap_or_i64`, `res_ok_ptr`, `res_err_ptr`, `res_unwrap_or_ptr`. |
| `std.vec` | Array dinamis terbatas berbasis buffer caller (`VecI64`, `VecU8`): `vec_i64_init`, `vec_i64_clear`, `vec_i64_is_empty`, `vec_i64_is_full`, `vec_i64_push`, `vec_i64_pop`, `vec_i64_get`, `vec_i64_get_or`, `vec_i64_set`, `vec_i64_swap_remove`, `vec_i64_contains`, `vec_u8_init`, `vec_u8_clear`, `vec_u8_push`, `vec_u8_pop`, `vec_u8_get`, `vec_u8_push_bytes`. |
| `std.map` | Hash map *open-addressing* FNV-1a + linear probing + tombstone (`MapU64`, `MapStr`): `map_u64_init`, `map_u64_set`, `map_u64_get`, `map_u64_get_or`, `map_u64_has`, `map_u64_del`, `map_u64_clear`, serta varian `map_str_*`. |
| `std.sched` | Event loop & task scheduler kooperatif zero-allocation lintas OS + `wasm32` (`SchedLoop`, `SchedTask`, `SchedChanI64`): `sched_loop_init`, `sched_spawn`, `sched_spawn_after_ms`, `sched_spawn_interval_ms`, `sched_yield_step`, `sched_sleep_task`, `sched_wait_fd`, `sched_wake_fd`, `sched_complete`, `sched_cancel`, `sched_next_ready`, `sched_active_count`, `sched_nearest_wait_ms`, `sched_task_result`, `sched_chan_init`, `sched_chan_push`, `sched_chan_pop`, `sched_chan_is_empty`, `sched_chan_len`. |

### Contoh: Scheduler Kooperatif (`std.sched`)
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

## 2. UI, Dialog & Data (`6` Modul)

| Modul | Fungsi / Peran Utama |
| :--- | :--- |
| `std.ui` | Konstanta tema, node layout, dan helper dimensi (`ui_default_window_size`, `ui_default_padding`, `ui_clamp_dim`). |
| `std.dialog` | Dialog native OS (Windows `MessageBoxW` + `comdlg32.dll` `OPENFILENAMEW`, fallback aman Linux): `dlg_msgbox`, `dlg_info`, `dlg_confirm`, `dlg_open_file`, `dlg_save_file`. |
| `std.json` | Pembaca JSON *depth-aware* zero-allocation (mencegah *shadowing* kunci bersarang): `json_byte`, `json_is_ws`, `json_skip_string`, `json_key_matches`, `json_find_key_val_pos`, `json_get_i64`, `json_get_bool`, `json_copy_str`. |
| `std.sqlite` | Wrapper SQLite3 native lintas OS dengan *parameterized binding* anti SQL injection: `sql_open`, `sql_close`, `sql_exec`, `sql_prepare`, `sql_bind_i64`, `sql_bind_text`, `sql_step`, `sql_reset`, `sql_col_i64`, `sql_col_text`, `sql_col_str`, `sql_errmsg`, `sql_finalize`. |
| `std.barcode` | Generator & decoder barcode 1D murni (Code 128 Set B, Code 39, EAN-13, UPC-A, EAN-8, ITF-14, Codabar) + ekspor SVG: `barcode_code128b`, `barcode_code39`, `barcode_ean13`, `barcode_upca`, `barcode_ean8`, `barcode_itf14`, `barcode_codabar`, `barcode1d_to_svg`, `barcode_decode_code128b`, `barcode_decode_ean13`. |
| `std.matrix2d` | Generator & decoder matriks 2D murni (QR Code ISO/IEC 18004 v1..6, DataMatrix, Compact Aztec) + SVG & raster ESC/POS: `qr_encode_m`, `qr_decode_m`, `datamatrix_encode`, `datamatrix_decode`, `aztec_compact_encode`, `aztec_compact_decode`, `matrix2d_to_svg`, `matrix2d_to_escpos_raster`. |

---

## 3. Jaringan & Web (`5` Modul)

| Modul | Fungsi / Peran Utama |
| :--- | :--- |
| `std.net` | Socket TCP/UDP **IPv4 & IPv6** + resolver DNS A/AAAA lintas OS (`ws2_32.dll` / raw Linux syscall): `net_init`, `net_tcp_open`, `net_tcp_connect`, `net_tcp_listen`, `net_tcp_accept`, `net_tcp_send`, `net_tcp_recv`, `net_tcp_close`, `net_set_timeout_ms`, `net_udp_*`, varian `net_tcp6_*` & `net_udp6_*`, `net_dns_resolve_via`, `net_dns_resolve_aaaa_via`, `net_resolve_host_ip`, `net_tcp_connect_host`. |
| `std.http` | Client & server HTTP/1.1 zero-allocation (mendukung IPv4, IPv6, timeout, redirect, *chunked* transfer encoding): `http_build_get`, `http_build_post_json`, `http_get_ipv4`, `http_get_ipv6`, `http_get_ipv4_follow`, `http_post_json_ipv4`, `http_post_json_ipv6`, `http_status_code`, `http_body_offset`, `http_find_header_val`, `http_content_length`, `http_is_chunked`, `http_decode_chunked`, `http_parse_req_line`, `http_build_response`, `http_send_response`. |
| `std.tls` | Client HTTPS/TLS 1.2/1.3 native lintas OS (Windows SChannel `secur32.dll` / WinHTTP; Linux OpenSSL): `tls_sc_open_host`, `tls_sc_open_ipv4`, `tls_sc_open_ipv6`, `tls_sc_write`, `tls_sc_read`, `tls_sc_close`, `tls_get`, `tls_get_body`, `tls_get_ex`, `tls_post_json`, `tls_post_json_ex`, `tls_ssl_open_fd`, `tls_ssl_write`, `tls_ssl_read`, `tls_ssl_close`. |
| `std.ws` | Client WebSocket RFC 6455 (`ws://` & `wss://`, IPv4/IPv6/auto-DNS, ping/pong): `ws_open_url`, `ws_open_ipv4`, `ws_open_ipv6`, `wss_open_host`, `wss_open_ipv4`, `wss_open_ipv6`, `ws_conn_send_text`, `ws_conn_send_binary`, `ws_conn_send_ping`, `ws_conn_recv`, `ws_conn_close`. |
| `std.mqtt` | Client MQTT 3.1.1 zero-allocation untuk IoT pub/sub: `mqtt_connect`, `mqtt_publish`, `mqtt_subscribe`, `mqtt_ping`, `mqtt_disconnect`, `mqtt_parse_publish`. |

---

## 4. Kriptografi, Post-Quantum & Web3 (`10` Modul)

| Modul | Fungsi / Peran Utama |
| :--- | :--- |
| `std.csprng` | Random kriptografis native OS (`BCryptGenRandom` Win7–11, `getrandom`/urandom Linux): `csprng_bytes`, `csprng_u64`. |
| `std.crypto` | Hash & KDF murni: `crc32_ieee`, `fnv1a_64`, `sha1_hash`, `sha256_hash` (+ streaming `init`/`update`/`final`), `sha512_hash`, `sha3_256_hash`, `keccak256_hash`, `shake128_hash`, `shake256_hash`, `ripemd160_hash`, `hash160`, `blake2b_hash`, `blake2s_hash`, `blake3_hash`, `hmac_sha256`, `hmac_sha512`, `hkdf_sha256`, `hkdf_sha512`, `pbkdf2_hmac_sha256`, `pbkdf2_hmac_sha512_64`, `scrypt_derive`, `ct_eq` (constant-time compare). |
| `std.aead` | Enkripsi terautentikasi murni: `chacha20_xor`, `hchacha20`, `poly1305_mac`, `chacha20_poly1305_encrypt`/`decrypt`, `xchacha20_poly1305_encrypt`/`decrypt`, `aes256_encrypt_block`, `aes256_gcm_encrypt`/`decrypt`. |
| `std.x25519` | ECDH X25519 (RFC 7748) & Schnorr BIP-340 (Bitcoin Taproot): `x25519_scalarmult`, `x25519_pubkey`, `bip340_pubkey_x`, `bip340_schnorr_sign`, `bip340_schnorr_verify`. |
| `std.ed25519` | Ed25519 (RFC 8032) murni untuk Solana & tanda tangan modern: `ed25519_pubkey`, `ed25519_sign`, `ed25519_verify`. |
| `std.secp256k1` | Kurva eliptik secp256k1 + ECDSA deterministik RFC 6979 low-S BIP-62 + recovery: `secp_pubkey_from_priv`, `secp_encode_compressed`, `secp_encode_uncompressed`, `secp_sign`, `secp_verify`, `secp_recover`. |
| `std.pqc` | Post-Quantum Cryptography **ML-KEM-768** (FIPS 203 / Kyber-768) murni: `mlkem768_keygen`, `mlkem768_encaps`, `mlkem768_decaps`. |
| `std.u256` | Aritmatika unsigned 256-bit & 512-bit tanpa `__int128`: `u256_from_be`/`to_be`, `u256_from_le`/`to_le`, `u256_add`, `u256_sub`, `u256_mul_wide`, `u256_mod_add`, `u256_mod_sub`, `u256_mod_mul`, `u256_mod_pow`, `u256_mod_inv_prime`, `u512_mod_u256`. |
| `std.wallet` | Derivasi BIP-39/BIP-32 & format alamat: `bip39_mnemonic_to_seed`, `bip32_master`, `bip32_derive_child`, `eth_address_from_priv`, `eth_address_eip55`, `btc_p2pkh_address`, `btc_p2wpkh_address`, `sol_address_from_seed`. |
| `std.web3` | RLP, ABI encoder/decoder, EIP-1559 (Type 2) signer, JSON-RPC HTTP/HTTPS/WS: `rlp_encode_*`, `abi_selector`, `abi_erc20_transfer`, `abi_erc20_balance_of`, `abi_decode_*`, `abi_encode_*`, `eth_sign_eip1559_tx`, `eth_personal_sign_hash`, `rpc_build_request`, `rpc_call_http_ipv4`/`ipv6`, `rpc_call_https_ipv4`/`ipv6`, `rpc_call_url_json`, `ws_rpc_subscribe`, `eth_rpc_block_number_http`, `sol_rpc_get_slot_http`, `btc_rpc_block_count_http`. |

---

## 5. Hardware & IoT (`11` Modul)

| Modul | Fungsi / Peran Utama |
| :--- | :--- |
| `std.device` | Framing biner, endianness, dan checksum protokol serial/USB (`read_u16_le`, `read_u16_be`, `xor_checksum`). |
| `std.serial` | UART / RS-232 / USB-CDC (Win32 DCB & Linux termios): `serial_open`, `serial_read`, `serial_read_line`, `serial_write`, `serial_close`, `serial_baud_code`. |
| `std.gpio` | Linux GPIO chardev ioctl v1, PWM & ADC sysfs (SBC/RPi/ARM64): `gpio_chip_open`, `gpio_chip_close`, `gpio_chip_lines`, `gpio_request_line`, `gpio_write`, `gpio_read`, `pwm_write_u64`, `adc_read_raw`. |
| `std.i2c` | Bus I2C Linux (`/dev/i2c-*`): `i2c_open`, `i2c_set_addr`, `i2c_write`, `i2c_read`, `i2c_write_reg`, `i2c_read_reg`, `i2c_read_u16_be`, `i2c_close`. |
| `std.spi` | Bus SPI full-duplex Linux (`/dev/spidev*.*`): `spi_open`, `spi_transfer`, `spi_close`. |
| `std.usb` | Akses USB raw & HID (WinUSB/HID & `libusb-1.0`): `hid_decode_keycode`, `usb_hid_available`, `usb_device_count`. |
| `std.bt` | Bluetooth Classic / BLE HCI & RFCOMM + parser beacon AD-structure: `bt_parse_ad_field`, `bt_radio_present`, `bt_open_hci_raw`, `bt_open_rfcomm`, `bt_close`. |
| `std.wifi` | Inspeksi WiFi / antarmuka jaringan (`wlanapi`/`iphlpapi` Win, `/proc/net` Linux): `wifi_service_ready`, `wifi_iface_count`, `net_best_iface_index`, `wifi_read_proc_wireless`, `net_read_proc_dev`. |
| `std.camera` | Capture kamera lintas OS (V4L2 Linux `/dev/video*` & Media Foundation Windows): `cam_open_v4l2`, `cam_query_cap`, `cam_set_format`, `cam_stream_on`, `cam_stream_off`, `cam_close`, `cam_mf_init`, `cam_mf_shutdown`. |
| `std.printer` | Printer thermal **ESC/POS**, dot-matrix **ESC/P**, label **ZPL** & **TSPL**, TCP port 9100, `winspool.drv`, dan CUPS: `escpos_*`, `escp_*`, `zpl_*`, `tspl_*`, `printer_send_tcp_ipv4`, `printer_send_raw`, `printer_cups_print_file`. |
| `std.biometric` | Fingerprint reader & scanner dokumen (WinBio/WIA Windows, libfprint/SANE Linux): `bio_fingerprint_unit_count`, `scanner_com_init`, `scanner_sane_init`. |
