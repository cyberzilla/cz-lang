// examples/czmini_viewer/proxy/czml_proxy.mjs
// Self-hosted CZML v1 Transcoding Proxy (Opera Mini Modern)
// ZERO npm dependencies! Uses built-in Node 26 http/zlib/WebSocket + any local Chromium/Brave/Chrome via CDP.
//
// Upgrades:
//   - Recursive Shadow DOM traversal (extracts Web Components like YouTube, Reddit, etc.)
//   - Smart SPA hydration wait (waits for meaningful rendered text, up to ~4.5s)
//   - Automatic URL normalization (e.g. "google.com" -> "https://google.com")
//   - YouTube WebP thumbnail fallback (rewrites i.ytimg.com vi_webp -> JPEG hqdefault.jpg for std.jpeg)
//   - SSRF Guard + AdBlock host filter + deduplicated PNG/JPEG/BMP asset bundling
//   - Extracts <input type="submit|button"> labels, <textarea>, <video> MEDIA_SLOT, sticky headers, and links

import http from "node:http";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import zlib from "node:zlib";
import dns from "node:dns/promises";
import net from "node:net";
import { spawn } from "node:child_process";

const ARGS = new Map();
for (const a of process.argv.slice(2)) {
  if (a.startsWith("--")) {
    const eq = a.indexOf("=");
    if (eq > 0) ARGS.set(a.slice(2, eq), a.slice(eq + 1));
    else ARGS.set(a.slice(2), "true");
  }
}

const PORT = Number(ARGS.get("port") || 8787);
const ALLOW_LOCAL_DEMO = ARGS.get("allow-local-demo") === "true";
const PARENT_PID = Number(ARGS.get("parent-pid") || 0);

const CZML_MAGIC = 0x4c4d5a43;
const CZML_VERSION = 1;
const CZML_FLAG_ZLIB = 0x0001;
const CZML_FLAG_MEDIA = 0x0004;

const SEC_STRINGS = 1;
const SEC_ASSETS = 2;
const SEC_ACTIONS = 3;
const SEC_NODES = 4;

const OP_RECT = 1;
const OP_TEXT = 3;
const OP_IMAGE = 4;
const OP_INPUT = 9;
const OP_MEDIA_SLOT = 10;

const NF_VISIBLE = 0x0001;
const NF_BOLD = 0x0002;
const NF_STICKY = 0x0004;
const NF_CENTER = 0x0010;
const NF_LEAD_SP = 0x0020;
const NF_TRAIL_SP = 0x0040;

const ACT_NAV_URL = 5;
const ACT_MEDIA_PLAY = 6;

const ASSET_PNG = 1;
const ASSET_JPEG = 2;
const ASSET_BMP = 3;

const MAX_ASSETS_PER_PAGE = 42;
const MAX_ASSET_BYTES = 180 * 1024;
const MAX_NODES = 3200;

const AD_BLOCK_HOSTS = [
  "doubleclick.net",
  "googlesyndication.com",
  "google-analytics.com",
  "googletagmanager.com",
  "adservice.google.com",
  "pagead2.googlesyndication.com",
  "connect.facebook.net",
  "analytics.tiktok.com",
  "scorecardresearch.com",
];

// Exact BigInt XXH64 matching std/xxh64.cz & std/czml.cz
const MASK64 = 0xffffffffffffffffn;
const P1 = 0x9e3779b185ebca87n;
const P2 = 0xc2b2ae3d27d4eb4fn;
const P3 = 0x165667b19e3779f9n;
const P4 = 0x85ebca77c2b2ae63n;
const P5 = 0x27d4eb2f165667c5n;
const rotl64 = (x, r) => ((x << r) | (x >> (64n - r))) & MASK64;
const mul64 = (a, b) => (a * b) & MASK64;
const add64 = (a, b) => (a + b) & MASK64;
const xxhRound = (acc, inp) => mul64(rotl64(add64(acc, mul64(inp, P2)), 31n), P1);
const xxhMerge = (acc, val) => add64(mul64(acc ^ xxhRound(0n, val), P1), P4);

function xxh64(buf, seed) {
  const len = buf.length;
  let pos = 0;
  let h;
  if (len >= 32) {
    let v1 = add64(add64(seed, P1), P2);
    let v2 = add64(seed, P2);
    let v3 = seed & MASK64;
    let v4 = (seed - P1) & MASK64;
    while (pos + 32 <= len) {
      v1 = xxhRound(v1, buf.readBigUInt64LE(pos));
      v2 = xxhRound(v2, buf.readBigUInt64LE(pos + 8));
      v3 = xxhRound(v3, buf.readBigUInt64LE(pos + 16));
      v4 = xxhRound(v4, buf.readBigUInt64LE(pos + 24));
      pos += 32;
    }
    h = add64(
      add64(rotl64(v1, 1n), rotl64(v2, 7n)),
      add64(rotl64(v3, 12n), rotl64(v4, 18n))
    );
    h = xxhMerge(h, v1);
    h = xxhMerge(h, v2);
    h = xxhMerge(h, v3);
    h = xxhMerge(h, v4);
  } else {
    h = add64(seed, P5);
  }
  h = add64(h, BigInt(len));
  while (pos + 8 <= len) {
    h = add64(mul64(rotl64(h ^ xxhRound(0n, buf.readBigUInt64LE(pos)), 27n), P1), P4);
    pos += 8;
  }
  while (pos + 4 <= len) {
    h = add64(mul64(rotl64(h ^ mul64(BigInt(buf.readUInt32LE(pos)), P1), 23n), P2), P3);
    pos += 4;
  }
  while (pos < len) {
    h = mul64(rotl64(h ^ mul64(BigInt(buf[pos]), P5), 11n), P1);
    pos += 1;
  }
  h = mul64(h ^ (h >> 33n), P2);
  h = mul64(h ^ (h >> 29n), P3);
  h = h ^ (h >> 32n);
  return h & MASK64;
}

const CZML_SEED = 0x435a4d4c3031n;
const IMG_SEED = 0x435a494d473031n;

function isPrivateIp(ip) {
  if (net.isIPv4(ip)) {
    const p = ip.split(".").map(Number);
    if (p[0] === 10 || p[0] === 127 || p[0] === 0) return true;
    if (p[0] === 169 && p[1] === 254) return true;
    if (p[0] === 172 && p[1] >= 16 && p[1] <= 31) return true;
    if (p[0] === 192 && p[1] === 168) return true;
    if (p[0] === 100 && p[1] >= 64 && p[1] <= 127) return true;
    return false;
  }
  if (net.isIPv6(ip)) {
    const l = ip.toLowerCase();
    if (l === "::1" || l === "::" || l.startsWith("fe80:") || l.startsWith("fc") || l.startsWith("fd")) return true;
    if (l.startsWith("::ffff:")) return isPrivateIp(l.slice(7));
  }
  return false;
}

function normalizeUserUrl(raw) {
  let s = String(raw || "").trim();
  if (!s) return "";
  if (/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(s)) return s;
  if (s.startsWith("127.") || s.startsWith("localhost")) return "http://" + s;
  if (/\s/.test(s) || !s.includes(".")) {
    return "https://en.wikipedia.org/w/index.php?search=" + encodeURIComponent(s);
  }
  return "https://" + s;
}

async function checkUrlAllowed(rawUrl) {
  const norm = normalizeUserUrl(rawUrl);
  let u;
  try {
    u = new URL(norm);
  } catch {
    return { ok: false, reason: "Invalid URL" };
  }
  if (u.protocol !== "http:" && u.protocol !== "https:") {
    return { ok: false, reason: "Only http/https allowed" };
  }
  if (ALLOW_LOCAL_DEMO && (u.hostname === "127.0.0.1" || u.hostname === "localhost")) {
    return { ok: true, url: u.href };
  }
  if (u.hostname === "localhost" || u.hostname.endsWith(".local")) {
    return { ok: false, reason: "Local host blocked (SSRF guard)" };
  }
  if (net.isIP(u.hostname)) {
    if (isPrivateIp(u.hostname)) return { ok: false, reason: "Private IP blocked (SSRF guard)" };
    return { ok: true, url: u.href };
  }
  try {
    const addrs = await dns.lookup(u.hostname, { all: true });
    for (const a of addrs) {
      if (isPrivateIp(a.address)) return { ok: false, reason: "Resolved private IP blocked (SSRF guard)" };
    }
  } catch {}
  return { ok: true, url: u.href };
}

function findBrowser() {
  const custom = ARGS.get("browser");
  if (custom && fs.existsSync(custom)) return custom;
  const candidates = [
    "C:\\Program Files\\BraveSoftware\\Brave-Browser\\Application\\brave.exe",
    "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe",
    "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
    "/usr/bin/chromium",
    "/usr/bin/chromium-browser",
    "/usr/bin/google-chrome",
  ];
  for (const c of candidates) {
    if (fs.existsSync(c)) return c;
  }
  throw new Error("No Chromium-based headless browser found. Pass --browser=<path>.");
}

class CdpBrowser {
  constructor(binPath) {
    this.binPath = binPath;
    this.port = 19333 + Math.floor(Math.random() * 500);
    this.userDir = "";
    this.proc = null;
    this.nextId = 1;
    this.ws = null;
    this.alive = false;
    this.starting = null;
    this.pending = new Map();
    this.queue = Promise.resolve();
  }

  _rejectAll(reason) {
    for (const [, p] of this.pending) {
      try { p.reject(new Error(reason)); } catch {}
    }
    this.pending.clear();
  }

  async restart() {
    this.close();
    this.port = 19333 + Math.floor(Math.random() * 500);
    this.nextId = 1;
    await this.start();
  }

  async ensureAlive() {
    if (this.alive && this.ws && this.ws.readyState === WebSocket.OPEN) return;
    if (!this.starting) {
      this.starting = this.restart().finally(() => { this.starting = null; });
    }
    await this.starting;
  }

  async start() {
    this.userDir = fs.mkdtempSync(path.join(os.tmpdir(), "czml_proxy_"));
    this.proc = spawn(
      this.binPath,
      [
        "--headless=new",
        "--disable-gpu",
        "--no-first-run",
        "--no-default-browser-check",
        "--disable-extensions",
        "--disable-background-networking",
        "--mute-audio",
        `--user-data-dir=${this.userDir}`,
        `--remote-debugging-port=${this.port}`,
        "about:blank",
      ],
      { stdio: "ignore" }
    );
    this.proc.on("exit", () => {
      this.alive = false;
      this._rejectAll("Browser process exited");
    });
    const deadline = Date.now() + 12000;
    let ver;
    while (Date.now() < deadline) {
      try {
        const res = await fetch(`http://127.0.0.1:${this.port}/json/list`);
        if (res.ok) {
          const list = await res.json();
          const page = list.find((t) => t.type === "page") || list[0];
          if (page && page.webSocketDebuggerUrl) {
            ver = page.webSocketDebuggerUrl;
            break;
          }
        }
      } catch {}
      await new Promise((r) => setTimeout(r, 120));
    }
    if (!ver) {
      this.close();
      throw new Error("CDP startup timed out");
    }

    await new Promise((resolve, reject) => {
      const ws = new WebSocket(ver);
      this.ws = ws;
      ws.addEventListener("open", () => { this.alive = true; resolve(); });
      ws.addEventListener("error", (e) => {
        this.alive = false;
        this._rejectAll("CDP websocket error");
        reject(e instanceof Error ? e : new Error("CDP websocket error"));
      });
      ws.addEventListener("close", () => {
        this.alive = false;
        this._rejectAll("CDP websocket closed");
      });
      ws.addEventListener("message", (ev) => {
        let msg;
        try { msg = JSON.parse(String(ev.data)); } catch { return; }
        if (msg.id && this.pending.has(msg.id)) {
          const p = this.pending.get(msg.id);
          this.pending.delete(msg.id);
          if (msg.error) p.reject(new Error(msg.error.message || "CDP error"));
          else p.resolve(msg.result);
        }
      });
    });

    await this.send("Page.enable");
    await this.send("Network.enable");
    await this.send("Network.setBlockedURLs", {
      urls: AD_BLOCK_HOSTS.map((h) => `*://*.${h}/*`).concat(AD_BLOCK_HOSTS.map((h) => `*://${h}/*`)),
    });
  }

  send(method, params = {}, timeoutMs = 8000) {
    if (!this.ws || this.ws.readyState !== WebSocket.OPEN) {
      return Promise.reject(new Error(`CDP not connected: ${method}`));
    }
    return new Promise((resolve, reject) => {
      const id = this.nextId++;
      const timer = setTimeout(() => {
        if (this.pending.has(id)) {
          this.pending.delete(id);
          reject(new Error(`CDP timeout: ${method}`));
        }
      }, timeoutMs);
      this.pending.set(id, {
        resolve: (v) => { clearTimeout(timer); resolve(v); },
        reject: (e) => { clearTimeout(timer); reject(e); },
      });
      try {
        this.ws.send(JSON.stringify({ id, method, params }));
      } catch (err) {
        clearTimeout(timer);
        this.pending.delete(id);
        reject(err);
      }
    });
  }

  async _extractPageOnce(url, vw, vh) {
    await this.ensureAlive();
    await this.send("Emulation.setDeviceMetricsOverride", {
      width: vw,
      height: vh,
      deviceScaleFactor: 1,
      mobile: false,
    });
    const nav = await this.send("Page.navigate", { url }, 12000);
    if (nav && nav.errorText && !/ABORTED/i.test(nav.errorText)) {
      throw new Error(`Navigation failed: ${nav.errorText}`);
    }

    // Wait intelligently for SPA hydration (YouTube, Reddit, X, GitHub, etc.) — early exits as soon as ready
    const isHeavySpa = /youtube\.com|youtu\.be|reddit\.com|x\.com|twitter\.com|instagram\.com|github\.com/i.test(url);
    const isGithub = /github\.com/i.test(url);
    const maxWait = isHeavySpa ? 9000 : 3200;
    const start = Date.now();
    while (Date.now() - start < maxWait) {
      await new Promise((r) => setTimeout(r, 300));
      try {
        const chk = await this.send("Runtime.evaluate", {
          expression: `(() => {
            const href = location.href || '';
            const rs = document.readyState;
            const txt = (document.body && document.body.innerText) ? document.body.innerText.trim().length : 0;
            const yt = document.querySelectorAll('ytd-rich-item-renderer, ytm-video-with-context-renderer, ytm-compact-video-renderer, ytd-video-renderer').length;
            const ytImg = document.querySelectorAll('img[src*="ytimg.com"], img[src*="i9.ytimg.com"]').length;
            return { href, rs, txt, yt, ytImg };
          })()`,
          returnByValue: true,
        }, 2500);
        const v = chk && chk.result ? chk.result.value : null;
        if (!v) continue;
        if (v.href.startsWith("chrome-error://")) {
          throw new Error(`Site unreachable: ${url}`);
        }
        // Wait one more frame and let GitHub React table finish hydrating timestamps
        if (isGithub) {
          if (v.rs === "complete" && v.txt >= 120) {
            await new Promise((r) => setTimeout(r, 1200));
            break;
          }
        } else if (isHeavySpa) {
          // Wait until thumbnails AND masthead SVGs (hamburger, YouTube logo, search, Sign in) finish hydrating
          const hdrCheck = await this.send("Runtime.evaluate", {
            expression: `document.querySelectorAll('ytd-masthead svg').length`,
            returnByValue: true,
          }, 1500).catch(() => null);
          const mastCnt = hdrCheck && hdrCheck.result ? hdrCheck.result.value : 0;
          if (v.yt >= 2 && v.txt >= 120 && ((v.ytImg >= 4 && mastCnt >= 6) || (Date.now() - start) >= 8500)) {
            await new Promise((r) => setTimeout(r, 600));
            break;
          }
        } else if (v.rs === "complete" && v.txt >= 20) {
          // Also wait briefly if visible <img> elements are still loading
          const imgs = await this.send("Runtime.evaluate", {
            expression: `(() => {
              const all = Array.from(document.querySelectorAll('img')).filter(i => { const r = i.getBoundingClientRect(); return r.width >= 20 && r.height >= 20 && r.top < ${vh}; });
              return all.filter(i => !i.complete).length;
            })()`,
            returnByValue: true,
          }, 1500).catch(() => null);
          const pending = imgs && imgs.result ? imgs.result.value : 0;
          if (!pending || (Date.now() - start) >= 2600) break;
        }
      } catch (e) {
        if (/Site unreachable/i.test(String(e.message || ""))) throw e;
      }
    }

    // Ensure pending SVG/font paints settle before DOM measurement & SVG clip screenshots
    try {
      await this.send("Runtime.evaluate", {
        expression: `new Promise(r => requestAnimationFrame(() => requestAnimationFrame(() => r(true))))`,
        awaitPromise: true,
        returnByValue: true,
      }, 2000);
    } catch {}

    const expr = `(() => {
        const maxNodes = ${MAX_NODES};
        const parseColor = (s) => {
          if (!s || s === 'transparent') return 0;
          const m = s.match(/rgba?\\((\\d+),\\s*(\\d+),\\s*(\\d+)(?:,\\s*([\\d.]+))?\\)/);
          if (!m) return 0;
          const a = m[4] === undefined ? 255 : Math.round(Math.max(0, Math.min(1, parseFloat(m[4]))) * 255);
          if (a === 0) return 0;
          return ((a & 255) << 24) | ((+m[1] & 255) << 16) | ((+m[2] & 255) << 8) | (+m[3] & 255);
        };
        const rewriteImgUrl = (u) => {
          if (!u) return '';
          const yt = u.match(/i\\.ytimg\\.com\\/vi(?:_webp)?\\/([a-zA-Z0-9_-]{6,})\\//);
          if (yt) return 'https://i.ytimg.com/vi/' + yt[1] + '/mqdefault.jpg';
          return u;
        };
        const locHref = location.href || '';
        if (locHref.startsWith('chrome-error://')) {
          return { err: 'Site unreachable or TLS error', title: '', bg: 0xFF0F172A, contentH: ${vh}, nodes: [] };
        }
        const bodyBg = document.body ? parseColor(getComputedStyle(document.body).backgroundColor) : 0;
        const htmlBg = document.documentElement ? parseColor(getComputedStyle(document.documentElement).backgroundColor) : 0;
        const out = {
          title: document.title || '',
          finalUrl: locHref,
          bg: bodyBg || htmlBg || 0xFFFFFFFF,
          contentH: Math.max(document.documentElement.scrollHeight || 0, document.body ? document.body.scrollHeight : 0, ${vh}),
          nodes: []
        };
        const sy = window.scrollY || 0;
        const push = (n) => { if (out.nodes.length < maxNodes) out.nodes.push(n); };
        let visited = 0;
        const maxVisit = 16000;
        const buildInputTemplate = (el) => {
          const host = (location.hostname || '').toLowerCase();
          const f = el.form || el.closest('form');
          const name = (el.getAttribute('name') || 'q').trim();
          if (f) {
            const meth = String(f.getAttribute('method') || 'get').toLowerCase();
            if (meth === 'get') {
              try {
                const rawAct = f.getAttribute('action') || location.href;
                const u = new URL(rawAct, location.href);
                u.searchParams.set(name, '__CZQ__');
                return u.href;
              } catch {}
            }
          }
          if (host.includes('google.')) return 'https://www.google.com/search?q=__CZQ__';
          if (host.includes('wikipedia.')) return location.origin + '/w/index.php?search=__CZQ__';
          if (host.includes('youtube.')) return 'https://www.youtube.com/results?search_query=__CZQ__';
          if (host.includes('github.')) return 'https://github.com/search?q=__CZQ__';
          return '';
        };
            const isEllipClip = (el) => {
          let cur = el;
          for (let d = 0; d < 3 && cur && cur !== document.body; d++) {
            const st = getComputedStyle(cur);
            if ((st.overflowY === 'hidden' || st.overflowY === 'clip') && (st.webkitLineClamp && st.webkitLineClamp !== 'none')) return cur;
            cur = cur.parentElement;
          }
          return null;
        };
        const emitLine = (text, rect) => ({ text: text.slice(0, 260), rect });
        const snapEllipsisForClamp = (textNode, lines) => {
          if (!lines.length) return lines;
          const clampEl = isEllipClip(textNode.parentElement);
          if (!clampEl) return lines;
          const cr = clampEl.getBoundingClientRect();
          const last = lines[lines.length - 1];
          if (last.rect.bottom <= cr.bottom + 2) return lines;
          // Drop clipped lines below clamp box and add "..." to last visible line
          const kept = lines.filter((l) => l.rect.top + 4 < cr.bottom);
          if (kept.length > 0) {
            const kl = kept[kept.length - 1];
            const cleaned = kl.text.replace(/[\\s.,;:!?-]+$/, '');
            kl.text = (cleaned.length > 3 ? cleaned.slice(0, Math.max(3, cleaned.length - 3)) : cleaned) + '...';
          }
          return kept;
        };
        const splitTextLines = (textNode, rawStr) => {
          const rng = document.createRange();
          rng.selectNodeContents(textNode);
          const rects = rng.getClientRects();
          if (!rects || rects.length === 0) return [];
          const par = textNode.parentElement;
          const pst = par ? getComputedStyle(par) : null;
          const isEllip = pst && pst.textOverflow === 'ellipsis' && (pst.overflowX === 'hidden' || pst.overflowX === 'clip');
          let maxRight = ${vw} - 8;
          let cp = par;
          for (let d = 0; d < 8 && cp && cp !== document.body; d++) {
            const cst = getComputedStyle(cp);
            if (cst.overflowX === 'hidden' || cst.overflowX === 'clip') {
              const crr = cp.getBoundingClientRect();
              if (crr.width >= 20 && crr.right < maxRight) maxRight = crr.right;
            }
            cp = cp.parentElement;
          }
          if (rects.length === 1) {
            let s = rawStr.replace(/\\s+/g, ' ').trim();
            if (!s) return [];
            const r = rects[0];
            if ((isEllip || r.right > maxRight + 2) && par) {
              const limitW = isEllip ? Math.min(par.getBoundingClientRect().width, maxRight - r.left) : (maxRight - r.left);
              if (limitW >= 20 && r.width > limitW + 2 && s.length > 4) {
                const keep = Math.max(3, Math.floor((s.length * Math.max(12, limitW - 10)) / r.width));
                s = s.slice(0, keep).replace(/[\\s.,;:!?-]+$/, '') + '...';
              }
            }
            return [{ text: s.slice(0, 260), rect: r }];
          }
          // Word-safe per-visual-line grouping using character-height check (NEVER splits words into single letters!)
          const lines = [];
          const val = textNode.nodeValue || '';
          const total = val.length;
          let pos = 0;
          let guard = 0;
          while (pos < total && lines.length < 16 && guard++ < 40) {
            while (pos < total && /\\s/.test(val[pos])) pos++;
            if (pos >= total) break;
            rng.setStart(textNode, pos);
            rng.setEnd(textNode, Math.min(total, pos + 1));
            const r0 = rng.getBoundingClientRect();
            const lineTop = r0.top;
            const lineH = Math.max(10, r0.height);
            let best = pos + 1;
            let lastGoodSpace = -1;
            let p = pos + 1;
            while (p <= total) {
              rng.setStart(textNode, pos);
              rng.setEnd(textNode, p);
              const rb = rng.getBoundingClientRect();
              if (rb.height > lineH * 1.55 || (rb.top > lineTop + 6)) break;
              best = p;
              if (p < total && /\\s/.test(val[p])) lastGoodSpace = p;
              // Fast-skip ahead by word chunks when still on the same line
              let nextSp = p;
              while (nextSp < total && !/\\s/.test(val[nextSp])) nextSp++;
              while (nextSp < total && /\\s/.test(val[nextSp])) nextSp++;
              if (nextSp > p) {
                rng.setStart(textNode, pos);
                rng.setEnd(textNode, nextSp);
                const rNext = rng.getBoundingClientRect();
                if (rNext.height <= lineH * 1.55 && rNext.top <= lineTop + 6) {
                  best = nextSp;
                  lastGoodSpace = nextSp;
                  p = nextSp;
                  continue;
                }
              }
              break;
            }
            if (best < total && lastGoodSpace > pos) best = lastGoodSpace;
            if (best <= pos) best = pos + 1;
            // If we stopped mid-word at the line end, include the rest of the current word only if it fits, else keep whole word on next line
            if (best < total && !/\\s/.test(val[best - 1]) && !/\\s/.test(val[best])) {
              let wb = best;
              while (wb > pos + 1 && !/\\s/.test(val[wb - 1])) wb--;
              if (wb > pos + 1) best = wb;
              else {
                let we = best;
                while (we < total && !/\\s/.test(val[we])) we++;
                best = we;
              }
            }
            rng.setStart(textNode, pos);
            rng.setEnd(textNode, best);
            const rLine = rng.getBoundingClientRect();
            let seg = val.slice(pos, best).replace(/\\s+/g, ' ').trim();
            if (seg && rLine.width >= 1 && rLine.height >= 1) {
              if (rLine.right > maxRight + 2 && seg.length > 4) {
                const limitW = Math.max(18, maxRight - rLine.left);
                const keep = Math.max(3, Math.floor((seg.length * Math.max(12, limitW - 10)) / rLine.width));
                seg = seg.slice(0, keep).replace(/[\\s.,;:!?-]+$/, '') + '...';
              }
              lines.push(emitLine(seg, rLine));
            }
            pos = best;
          }
          // Never break a single unspaced token/domain mid-word (e.g. "freeCodeCamp.org")
          const cleanRaw = rawStr.replace(/\\s+/g, ' ').trim();
          if (cleanRaw && !cleanRaw.includes(' ') && lines.length === 2 && lines[1].text.length <= 5) {
            return [emitLine(cleanRaw, { left: lines[0].rect.left, top: lines[0].rect.top, width: Math.min(lines[0].rect.width + lines[1].rect.width, maxRight - lines[0].rect.left), height: lines[0].rect.height, right: Math.min(lines[0].rect.left + lines[0].rect.width + lines[1].rect.width, maxRight), bottom: lines[0].rect.bottom })];
          }
          return snapEllipsisForClamp(textNode, lines);
        };

        // Recursive DOM + Shadow DOM walker with clip-bounds and sr-only/mask-icon filtering
        const walk = (node, depth, inheritHref, inheritSticky, clip) => {
          if (!node || depth > 64 || out.nodes.length >= maxNodes || visited++ > maxVisit) return;
          if (node.nodeType === 1) {
            const tag = node.tagName;
            if (tag === 'SCRIPT' || tag === 'STYLE' || tag === 'NOSCRIPT' || tag === 'META' || tag === 'LINK' || tag === 'PATH') return;
            const st = getComputedStyle(node);
            if (st.display === 'none' || st.visibility === 'hidden' || parseFloat(st.opacity) < 0.05) return;
            const r = node.getBoundingClientRect();
            // Skip screen-reader-only / clipped 1px hidden elements and GitHub collapsed overflow nav items
            if (tag !== 'BODY' && tag !== 'HTML') {
              if (node.getAttribute && node.getAttribute('data-visibility') === 'hidden') return;
              const cp = st.clip || '';
              const cpath = st.clipPath || '';
              if (cp === 'rect(1px, 1px, 1px, 1px)' || cp === 'rect(0px, 0px, 0px, 0px)' ||
                  cpath.includes('inset(50%)') ||
                  (r.width <= 1 && r.height <= 1 && (st.overflow === 'hidden' || st.overflowX === 'hidden' || st.overflowY === 'hidden'))) {
                return;
              }
            }
            const hasBox = r.width >= 2 && r.height >= 2;
            const x = Math.round(r.left);
            const y = Math.round(r.top + (st.position === 'fixed' ? 0 : sy));
            const w = Math.round(r.width);
            const h = Math.round(r.height);
            if (tag === 'TR') {
              const tr = node.getBoundingClientRect();
              if (tr.height === 0 && tr.width === 0) return;
            }
            // Skip duplicate mobile-hidden table-cells (0x0) while keeping visible row cells
            if (tag === 'TD' || tag === 'TH') {
              if (r.width === 0 || r.height === 0) return;
            }
            const sticky = (inheritSticky || st.position === 'fixed' || st.position === 'sticky') ? 1 : 0;
            const href = (tag === 'A' && node.href) ? node.href : inheritHref;
            const bg = parseColor(st.backgroundColor);
            const br = parseColor(st.borderTopColor);
            const bw = Math.round(parseFloat(st.borderTopWidth) || 0);
            const rad = Math.min(200, Math.round(parseFloat(st.borderTopLeftRadius) || 0));
            const isMaskIcon = (st.maskImage && st.maskImage !== 'none') || (st.webkitMaskImage && st.webkitMaskImage !== 'none');

            // Propagate clip bounds for scrollable chip/tab bars and line-clamped titles (never shrink inline-block text wrappers!)
            let nextClip = clip;
            if (hasBox && w >= 20 && !sticky) {
              let nx0 = clip.x0, nx1 = clip.x1, ny0 = clip.y0, ny1 = clip.y1;
              if (st.display !== 'inline-block' && st.display !== 'inline' && w >= 80 &&
                  (st.overflowX === 'hidden' || st.overflowX === 'clip' || st.overflowX === 'auto' || st.overflowX === 'scroll')) {
                nx0 = Math.max(nx0, x);
                nx1 = Math.min(nx1, x + w);
              }
              const isLineClamp = (st.webkitLineClamp && st.webkitLineClamp !== 'none') ||
                (tag === 'H1' || tag === 'H2' || tag === 'H3' || tag === 'YT-FORMATTED-STRING');
              const isClippedNav = (tag === 'NAV' || tag === 'UL') && h >= 20 && h <= 64 && (st.overflowY === 'hidden' || st.overflowY === 'clip');
              if ((isLineClamp && h >= 14 && h <= 160 && (st.overflowY === 'hidden' || st.overflowY === 'clip')) || isClippedNav) {
                ny0 = Math.max(ny0, y);
                ny1 = Math.min(ny1, y + h);
              }
              nextClip = { x0: nx0, x1: nx1, y0: ny0, y1: ny1 };
            }
            const inHorizClip = (x + w > clip.x0 + 2 && x < clip.x1 - 2);
            const inVertClip = sticky ? true : (y + h > clip.y0 + 1 && y < clip.y1 - 1);

            if (hasBox) {
              if (tag === 'SVG' || tag === 'svg') {
                if (w >= 12 && h >= 12 && w <= 420 && h <= 180) {
                  const isLogo = (w >= 48 && h >= 18);
                  push({ kind: 'svg', x, y, w, h, color: 0, color2: 0, radius: 0, bw: 0, fs: isLogo ? 1 : 0, bold: 0, sticky, text: '', href, src: '' });
                }
                return;
              }
              if (inHorizClip && inVertClip) {
              if (tag === 'VIDEO') {
                push({ kind: 'media', x, y, w, h, color: 0xFF0F172A, color2: 0xFF334155, radius: rad, bw: 1, fs: 0, bold: 0, sticky, text: '', href: node.currentSrc || node.poster || href, src: rewriteImgUrl(node.poster || '') });
                return;
              } else if (tag === 'IMG') {
                const src = rewriteImgUrl(node.currentSrc || node.src || node.getAttribute('data-src') || '');
                const sl = src.toLowerCase();
                if (src && w >= 10 && h >= 10) {
                  if (sl.startsWith('data:image/svg') || sl.split('?')[0].endsWith('.svg')) {
                    // Snapshot vector <img> wordmarks & icons (e.g. Wikipedia logo/tagline, HN [Y]) cleanly via CDP clip!
                    push({ kind: 'svg', x, y, w, h, color: 0, color2: 0, radius: 0, bw: 0, fs: (w >= 48 && h >= 10) ? 1 : 0, bold: 0, sticky, text: '', href, src: '' });
                  } else if (w >= 12 && h >= 12) {
                    push({ kind: 'img', x, y, w, h, color: bg, color2: 0, radius: rad, bw: 0, fs: 0, bold: 0, sticky, text: node.alt || '', href, src });
                  }
                }
                return;
              } else if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT') {
                const itype = (node.type || '').toLowerCase();
                if (itype === 'hidden') return;
                const isBtn = (itype === 'submit' || itype === 'button');
                const tmpl = isBtn ? '' : buildInputTemplate(node);
                // Preserve real transparent CSS backgrounds on textareas/inputs (e.g. Google search box!)
                // Still emit an interactive hitbox OP_INPUT when a search template exists so clicking focuses it!
                const finalBg = isBtn ? (bg || 0xFF303134) : bg;
                const finalBr = isBtn ? (br || 0) : ((bw > 0) ? br : 0);
                const finalBw = (finalBr >>> 24) > 0 ? bw : 0;
                if ((finalBg >>> 24) > 0 || finalBw > 0 || tmpl) {
                  push({ kind: isBtn ? 'rect' : 'input', x, y, w, h, color: finalBg, color2: finalBr, radius: rad, bw: finalBw, fs: 13, bold: 0, sticky, text: '', href: tmpl });
                }
                const lbl = (node.value || node.placeholder || '').trim();
                if (lbl) {
                  const fs = Math.min(16, Math.max(11, Math.round(parseFloat(st.fontSize) || 13)));
                  if (isBtn) {
                    push({ kind: 'text', x, y, w, h, color: parseColor(st.color) || 0xFFE8EAED, color2: 0, radius: 0, bw: 0, fs, bold: 1, center: 1, sticky, text: lbl.slice(0, 80), href: '' });
                  } else {
                    push({ kind: 'text', x: x + 8, y: y + Math.max(2, Math.round((h - fs - 4) / 2)), w: Math.max(16, w - 12), h: fs + 6, color: parseColor(st.color) || 0xFFE8EAED, color2: 0, radius: 0, bw: 0, fs, bold: 0, center: 0, sticky, text: lbl.slice(0, 80), href: '' });
                  }
                }
                return;
              } else if (tag === 'SVG' || tag === 'svg') {
                // Capture visible SVG logos AND small crisp icons (12..420px: Octicons, search lens, menu, sign-in, etc.)
                if (w >= 12 && h >= 12 && w <= 420 && h <= 180) {
                  const isLogo = (w >= 48 && h >= 18);
                  push({ kind: 'svg', x, y, w, h, color: 0, color2: 0, radius: 0, bw: 0, fs: isLogo ? 1 : 0, bold: 0, sticky, text: '', href, src: '' });
                }
                return;
              } else if (isMaskIcon && w >= 14 && h >= 14 && w <= 32 && h <= 32) {
                // Capture CSS mask-image UI icons (e.g. Wikipedia menu, search, appearance, user) via CDP clip instead of dark boxes!
                push({ kind: 'svg', x, y, w, h, color: 0, color2: 0, radius: 0, bw: 0, fs: 0, bold: 0, sticky, text: '', href, src: '' });
                return;
              } else if (!isMaskIcon && tag !== 'BODY' && tag !== 'HTML' && ((bg >>> 24) > 0 || (bw > 0 && (br >>> 24) > 0))) {
                // Skip GitHub skeleton shimmer placeholders (overlaying React text while hydrating)
                if (!(w >= ${vw} - 2 && h >= 1200 && bg === out.bg)) {
                  const isSkeleton = (w >= 60 && h >= 16 && h <= 24 && (node.className || '').toString().includes('Skeleton'));
                  if (!isSkeleton) {
                    push({ kind: 'rect', x, y, w, h, color: bg, color2: br, radius: rad, bw, fs: 0, bold: 0, sticky, text: '', href });
                  }
                }
                // Check CSS ::before / ::after background or mask icons inside buttons/links (e.g. MDN hero Search)
                if ((tag === 'BUTTON' || tag === 'A') && w >= 24 && h >= 20 && w <= 160 && h <= 56) {
                  const bef = getComputedStyle(node, '::before');
                  if (bef && ((bef.backgroundImage && bef.backgroundImage !== 'none') || (bef.maskImage && bef.maskImage !== 'none') || (bef.webkitMaskImage && bef.webkitMaskImage !== 'none'))) {
                    const padL = Math.max(6, Math.round(parseFloat(st.paddingLeft) || 10));
                    push({ kind: 'svg', x: x + padL, y: y + Math.round((h - 16) / 2), w: 16, h: 16, color: 0, color2: 0, radius: 0, bw: 0, fs: 0, bold: 0, sticky, text: '', href, src: '' });
                  }
                }
              } else if (tag === 'DIV' && st.backgroundImage && st.backgroundImage.includes('url(') && w >= 8 && h >= 8 && w <= 24 && h <= 24) {
                // Capture tiny CSS background-image icons (e.g. Hacker News upvote triangles)
                push({ kind: 'svg', x, y, w, h, color: 0, color2: 0, radius: 0, bw: 0, fs: 0, bold: 0, sticky, text: '', href, src: '' });
                return;
              } else if ((tag === 'SPAN' || tag === 'I') && w >= 12 && h >= 12 && w <= 28 && h <= 28) {
                const bef = getComputedStyle(node, '::before');
                if (bef && ((bef.maskImage && bef.maskImage !== 'none') || (bef.webkitMaskImage && bef.webkitMaskImage !== 'none') || (bef.backgroundImage && bef.backgroundImage.includes('url(')))) {
                  push({ kind: 'svg', x, y, w, h, color: 0, color2: 0, radius: 0, bw: 0, fs: 0, bold: 0, sticky, text: '', href, src: '' });
                  return;
                }
              }
              }
            }

            if (tag === 'SVG' || tag === 'svg') return;
            if (tag === 'RELATIVE-TIME') {
              // Avoid double-drawing light DOM fallback date + shadowRoot relative text
              if (node.shadowRoot && node.shadowRoot.textContent.trim()) {
                for (const ch of node.shadowRoot.childNodes) walk(ch, depth + 1, href, sticky, nextClip);
                return;
              }
            }
            if (node.shadowRoot) {
              for (const ch of node.shadowRoot.childNodes) walk(ch, depth + 1, href, sticky, nextClip);
            }
            for (const ch of node.childNodes) walk(ch, depth + 1, href, sticky, nextClip);
          } else if (node.nodeType === 3) {
            // Capture Hacker News [Y] & tiny UI <img> icons even if they're SVG/GIF,
            // and capture Wikipedia vector-header mask icons!
            const raw = (node.nodeValue || '');
            if (!raw || !raw.trim()) return;
            const par = node.parentElement;
            if (!par) return;
            const pst = getComputedStyle(par);
            if (pst.display === 'none' || pst.visibility === 'hidden') return;
            const hadLeadWs = /^\\s/.test(raw);
            const hadTrailWs = /\\s$/.test(raw);
            const lines = splitTextLines(node, raw);
            if (!lines.length) {
              // Fallback for truncated inline-block/flex text (e.g. GitHub ".agents/skills/cz-lang")
              const pr = par.getBoundingClientRect();
              if (pr.width >= 6 && pr.height >= 8) {
                const s = raw.replace(/\\s+/g, ' ').trim();
                if (s) {
                  lines.push({ text: s.slice(0, 260), rect: pr });
                }
              }
            }
            if (!lines.length) return;
            const fw = parseInt(pst.fontWeight, 10) || 400;
            const fs = Math.max(10, Math.min(34, Math.round(parseFloat(pst.fontSize) || 14)));
            const tc = parseColor(pst.color) || 0xFF0F172A;
            const isSticky = (inheritSticky || pst.position === 'fixed' || pst.position === 'sticky') ? 1 : 0;
            const isBold = fw >= 600 ? 1 : 0;
            for (let li = 0; li < lines.length; li++) {
              const ln = lines[li];
              const tx = Math.round(ln.rect.left);
              const ty = Math.round(ln.rect.top + (isSticky ? 0 : sy));
              const tw = Math.round(ln.rect.width);
              const th = Math.round(ln.rect.height);
              if (tw < 1 || th < 1) continue;
              if (tx + tw <= clip.x0 + 2 || tx >= clip.x1 - 2) continue;
              if (!isSticky && (ty + 4 >= clip.y1 || ty + th - 4 <= clip.y0)) continue;
              // Encode DOM-significant whitespace directly in bit flags (NF_LEAD_SP=0x20, NF_TRAIL_SP=0x40)
              const spFlags = ((li === 0 && hadLeadWs) ? 1 : 0) | ((li === lines.length - 1 && hadTrailWs) ? 2 : 0);
              push({
                kind: 'text',
                x: tx,
                y: ty,
                w: tw,
                h: th,
                color: tc,
                color2: 0,
                radius: 0,
                bw: 0,
                fs,
                bold: isBold,
                sticky: isSticky,
                spFlags,
                text: ln.text,
                href: inheritHref
              });
            }
          }
        };

        // Also emit <relative-time> shadow text cleanly even if shadowRoot is closed/empty
        const pushRelTime = (el, sy) => {
          const r = el.getBoundingClientRect();
          if (r.width < 2 || r.height < 2) return;
          const t = (el.textContent || '').trim();
          if (!t) return;
          const st = getComputedStyle(el);
          push({ kind: 'text', x: Math.round(r.left), y: Math.round(r.top + sy), w: Math.round(r.width), h: Math.round(r.height), color: parseColor(st.color) || 0xFF9198A1, color2: 0, radius: 0, bw: 0, fs: 12, bold: 0, sticky: 0, spFlags: 0, text: t.slice(0, 40), href: '' });
        };
        const snapShadowSvgs = (root, depth) => {
          if (!root || depth > 4) return;
          for (const el of root.querySelectorAll('*')) {
            const st = getComputedStyle(el);
            const r = el.getBoundingClientRect();
            if (el.tagName === 'SVG' || el.tagName === 'svg') {
              if (r.width >= 12 && r.height >= 12 && r.width <= 420 && r.height <= 180 && r.left >= 0 && r.right <= ${vw} && r.top >= 0 && r.bottom <= ${vh}) {
                push({ kind: 'svg', x: Math.round(r.left), y: Math.round(r.top + sy), w: Math.round(r.width), h: Math.round(r.height), color: 0, color2: 0, radius: 0, bw: 0, fs: (r.width >= 48 && r.height >= 18) ? 1 : 0, bold: 0, sticky: 0, text: '', href: '', src: '' });
              }
            } else if (((st.maskImage && st.maskImage !== 'none') || (st.webkitMaskImage && st.webkitMaskImage !== 'none')) && r.width >= 12 && r.height >= 12 && r.width <= 32 && r.height <= 32 && r.left >= 0 && r.right <= ${vw} && r.top >= 0 && r.bottom <= ${vh}) {
              push({ kind: 'svg', x: Math.round(r.left), y: Math.round(r.top + sy), w: Math.round(r.width), h: Math.round(r.height), color: 0, color2: 0, radius: 0, bw: 0, fs: 0, bold: 0, sticky: 0, text: '', href: '', src: '' });
            } else if (el.shadowRoot) {
              snapShadowSvgs(el.shadowRoot, depth + 1);
            }
          }
        };
        const snapYtSignInIcon = () => {
          for (const svg of document.querySelectorAll('ytd-masthead svg')) {
            const r = svg.getBoundingClientRect();
            const px = Math.round(r.left);
            const py = Math.round(r.top);
            if (r.width >= 16 && r.height >= 16 && r.width <= 180 && px >= 0 && px + Math.round(r.width) <= ${vw} && py >= 0 && py <= 80) {
              const isLogo = (r.width >= 48 && r.height >= 18);
              push({ kind: 'svg', x: px, y: py, w: Math.round(r.width), h: Math.round(r.height), color: 0, color2: 0, radius: 0, bw: 0, fs: isLogo ? 1 : 0, bold: 0, sticky: 1, text: '', href: '', src: '' });
            }
          }
        };
        // Also capture MDN hero Search shadow/pseudo icon if rendered as an inline button icon
        const snapMdButtonIcons = () => {
          for (const el of document.querySelectorAll('mdn-homepage-search, mdn-search-button')) {
            if (el.shadowRoot) snapShadowSvgs(el.shadowRoot, 0);
          }
        };
        if (document.body) {
          walk(document.body, 0, '', 0, { x0: 0, x1: ${vw}, y0: -100000, y1: 1000000 });
          snapYtSignInIcon();
          snapMdButtonIcons();
          for (const rt of document.querySelectorAll('relative-time')) {
            if (!rt.shadowRoot) pushRelTime(rt, sy);
          }
        }
        // Deduplicate overlapping identical text nodes using exact proximity (eliminates straddling double duration badges!)
        const keptText = [];
        const seenSvg = new Set();
        out.nodes = out.nodes.filter((n) => {
          if (n.kind === 'svg') {
            const sk = Math.round(n.x / 6) + '|' + Math.round(n.y / 6) + '|' + Math.round(n.w / 8);
            if (seenSvg.has(sk)) return false;
            seenSvg.add(sk);
            return true;
          }
          if (n.kind !== 'text') return true;
          if (n.text.length >= 3) {
            for (let ti = keptText.length - 1; ti >= 0; ti--) {
              const kt = keptText[ti];
              if (kt.text === n.text && Math.abs(kt.x - n.x) < 32 && Math.abs(kt.y - n.y) < 18) return false;
            }
          }
          keptText.push(n);
          return true;
        });
        // Move sticky SVG icons to render AFTER their sticky button background rects (z-order fix for YouTube Sign in circle!)
        const nonStickySvg = [];
        const stickySvg = [];
        for (const n of out.nodes) {
          if (n.kind === 'svg' && n.sticky && !n.src) stickySvg.push(n);
          else nonStickySvg.push(n);
        }
        out.nodes = nonStickySvg.concat(stickySvg);
        // Also keep exact count clean (remove unused temp field)
        let mh = out.contentH;
        for (const n of out.nodes) { if (!n.sticky && n.y + n.h > mh) mh = n.y + n.h; }
        out.contentH = mh;
        return out;
      })()`;

    const res = await this.send("Runtime.evaluate", { expression: expr, returnByValue: true }, 8000);
    if (res.exceptionDetails) {
      throw new Error(res.exceptionDetails.text || "DOM extract failed");
    }
    const page = res.result.value;
    if (!page || page.err) {
      throw new Error((page && page.err) || "Empty DOM response");
    }
    if (String(page.finalUrl || "").includes("/sorry/index")) {
      throw new Error("Site blocked automated browser (anti-bot gate)");
    }
    if ((!page.nodes || page.nodes.length === 0) && (!url.startsWith("about:"))) {
      throw new Error("Page rendered empty content");
    }

    // Capture visible SVGs / CSS-mask icons as crisp inline PNGs; skip small non-sticky overlay icons
    // whose opaque screenshot clip would cover visible text behind them (e.g. YT filter ">" & chapter "⌄" chevrons).
    const textBoxes = (page.nodes || []).filter((n) => n.kind === "text");
    const overlapsText = (sn) => textBoxes.some((t) =>
      Math.min(sn.x + sn.w, t.x + t.w) - Math.max(sn.x, t.x) > 2 &&
      Math.min(sn.y + sn.h, t.y + t.h) - Math.max(sn.y, t.y) > 2
    );
    const svgNodes = (page.nodes || []).filter((n) =>
      n.kind === "svg" && n.x >= 0 && n.y >= 0 && n.x + n.w <= vw && n.y + n.h <= vh &&
      (n.sticky || n.fs || !overlapsText(n))
    );
    svgNodes.sort((a, b) => ((b.fs || 0) - (a.fs || 0)) || ((b.sticky || 0) - (a.sticky || 0)) || (a.y - b.y) || (a.x - b.x));
    let svgDone = 0;
    let logoDone = 0;
    let iconDone = 0;
    for (const n of svgNodes) {
      const isLogo = !!n.fs;
      if (isLogo && logoDone >= 6) continue;
      if (!isLogo && iconDone >= 24) continue;
      if (svgDone >= 30) break;
      let shot = null;
      for (let retry = 0; retry < 2 && !shot; retry++) {
        try {
          shot = await this.send("Page.captureScreenshot", {
            format: "png",
            captureBeyondViewport: false,
            clip: { x: n.x, y: n.y, width: n.w, height: n.h, scale: 1 },
          }, 3500);
        } catch {
          await new Promise((r) => setTimeout(r, 80));
        }
      }
      if (shot && shot.data) {
        const pngBuf = Buffer.from(shot.data, "base64");
        if (pngBuf.length > 0 && pngBuf.length <= MAX_ASSET_BYTES) {
          n.kind = "img";
          n.inlinePng = pngBuf;
          svgDone++;
          if (isLogo) logoDone++; else iconDone++;
        }
      }
    }
    page.nodes = (page.nodes || []).filter((n) => n.kind !== "svg");
    return page;
  }

  async extractPage(url, vw, vh) {
    const task = async () => {
      try {
        return await this._extractPageOnce(url, vw, vh);
      } catch (err) {
        const msg = String((err && err.message) || err);
        // Auto-recover browser instance on CDP disconnect/timeout/crash once
        if (/CDP|websocket|closed|exited|timeout|Target closed/i.test(msg)) {
          await this.restart();
          return await this._extractPageOnce(url, vw, vh);
        }
        throw err;
      }
    };
    const next = this.queue.then(task, task);
    this.queue = next.catch(() => {});
    return next;
  }

  close() {
    this.alive = false;
    this._rejectAll("Proxy closing");
    try { if (this.ws) this.ws.close(); } catch {}
    this.ws = null;
    // Force hard termination of entire Chromium process tree when proxy dies
    try {
      if (this.proc && this.proc.pid) {
        if (process.platform === "win32") spawn("taskkill", ["/pid", String(this.proc.pid), "/T", "/F"], { stdio: "ignore" });
        else this.proc.kill("SIGKILL");
      }
    } catch {}
    this.proc = null;
    if (this.userDir) {
      try { fs.rmSync(this.userDir, { recursive: true, force: true }); } catch {}
      this.userDir = "";
    }
  }
}

async function fetchImageAsset(rawUrl) {
  if (!rawUrl || (!rawUrl.startsWith("http://") && !rawUrl.startsWith("https://"))) return null;
  const chk = await checkUrlAllowed(rawUrl);
  if (!chk.ok) return null;
  const ctrl = new AbortController();
  const t = setTimeout(() => ctrl.abort(), 4500);
  try {
    const res = await fetch(chk.url, { signal: ctrl.signal, redirect: "follow" });
    if (!res.ok) return null;
    // Re-check final URL after redirects against SSRF guard
    if (res.url && res.url !== chk.url) {
      const rchk = await checkUrlAllowed(res.url);
      if (!rchk.ok) return null;
    }
    const ct = (res.headers.get("content-type") || "").toLowerCase();
    const cl = Number(res.headers.get("content-length") || 0);
    if (cl > MAX_ASSET_BYTES) return null;
    const reader = res.body ? res.body.getReader() : null;
    let arr;
    if (reader) {
      const parts = [];
      let got = 0;
      while (true) {
        const { done, value } = await reader.read();
        if (done) break;
        got += value.byteLength;
        if (got > MAX_ASSET_BYTES) {
          try { await reader.cancel(); } catch {}
          return null;
        }
        parts.push(Buffer.from(value));
      }
      arr = Buffer.concat(parts);
    } else {
      arr = Buffer.from(await res.arrayBuffer());
      if (arr.length > MAX_ASSET_BYTES) return null;
    }
    if (arr.length === 0) return null;
    let kind = 0;
    if (ct.includes("png") || (arr.length >= 8 && arr[0] === 0x89 && arr[1] === 0x50)) kind = ASSET_PNG;
    else if (ct.includes("jpeg") || ct.includes("jpg") || (arr.length >= 2 && arr[0] === 0xff && arr[1] === 0xd8)) kind = ASSET_JPEG;
    else if (ct.includes("bmp") || (arr.length >= 2 && arr[0] === 0x42 && arr[1] === 0x4d)) kind = ASSET_BMP;
    else return null;
    return { kind, bytes: arr, hash: xxh64(arr, IMG_SEED) };
  } catch {
    return null;
  } finally {
    clearTimeout(t);
  }
}

async function encodeCzml(page, pageId, vw, vh) {
  const strMap = new Map();
  const strSpans = [];
  const strBufs = [];
  let strOff = 0;
  const addStr = (s) => {
    const key = String(s || "");
    if (strMap.has(key)) return strMap.get(key);
    const id = strSpans.length;
    const b = Buffer.from(key, "utf8");
    strSpans.push({ off: strOff, len: b.length });
    strBufs.push(b);
    strOff += b.length;
    strMap.set(key, id);
    return id;
  };

  // Deduplicate & prioritize inline SVG logos & icons FIRST (with exact content-hash dedup across SVGs too!)
  const assetUrlToId = new Map();
  const assetHashToId = new Map();
  const assets = [];
  const assetBlobs = [];
  let assetBlobOff = 0;
  const inlineAssetByNode = new Map();
  for (const n of page.nodes || []) {
    if (n.inlinePng && assets.length < MAX_ASSETS_PER_PAGE) {
      const h = xxh64(n.inlinePng, IMG_SEED);
      const hk = h.toString(16);
      if (assetHashToId.has(hk)) {
        inlineAssetByNode.set(n, assetHashToId.get(hk));
        continue;
      }
      const idx = assets.length;
      assets.push({ hash: h, kind: ASSET_PNG, dataOff: assetBlobOff, dataLen: n.inlinePng.length });
      assetBlobs.push(n.inlinePng);
      assetBlobOff += n.inlinePng.length;
      assetHashToId.set(hk, idx);
      inlineAssetByNode.set(n, idx);
    }
  }
  const imgSlots = Math.max(0, MAX_ASSETS_PER_PAGE - assets.length);
  const imgCandidates = [];
  const seenImg = new Set();
  for (const n of page.nodes || []) {
    const u = (n.kind === "img" || n.kind === "media") ? n.src : "";
    if (u && !seenImg.has(u)) {
      seenImg.add(u);
      const visRank = (n.y >= 0 && n.y < vh) ? 0 : 1;
      imgCandidates.push({ u, visRank, area: (n.w || 0) * (n.h || 0) });
    }
  }
  imgCandidates.sort((a, b) => (a.visRank - b.visRank) || (b.area - a.area));
  const wantedUrls = imgCandidates.slice(0, imgSlots).map((c) => c.u);
  for (const u of wantedUrls) assetUrlToId.set(u, -1);
  const fetched = await Promise.all(wantedUrls.map(async (u) => ({ u, asset: await fetchImageAsset(u) })));
  for (const item of fetched) {
    if (!item.asset) continue;
    const hk = item.asset.hash.toString(16);
    if (assetHashToId.has(hk)) {
      assetUrlToId.set(item.u, assetHashToId.get(hk));
      continue;
    }
    const idx = assets.length;
    assets.push({
      hash: item.asset.hash,
      kind: item.asset.kind,
      dataOff: assetBlobOff,
      dataLen: item.asset.bytes.length,
    });
    assetBlobs.push(item.asset.bytes);
    assetBlobOff += item.asset.bytes.length;
    assetHashToId.set(hk, idx);
    assetUrlToId.set(item.u, idx);
  }

  const actions = [];
  const addAction = (op, target, val, strId) => {
    actions.push({ op, target, val, strId });
    return actions.length;
  };

  const nodes = [];
  let flags = 0;
  let contentH = Math.max(vh, page.contentH || vh);
  let nextId = 1;

  for (const n of page.nodes || []) {
    const id = nextId++;
    let op = OP_RECT;
    let nf = NF_VISIBLE;
    if (n.sticky) nf |= NF_STICKY;
    if (n.bold) nf |= NF_BOLD;
    if (n.center) nf |= NF_CENTER;
    if (n.spFlags & 1) nf |= NF_LEAD_SP;
    if (n.spFlags & 2) nf |= NF_TRAIL_SP;

    let sid = 0;
    let aid = 0;
    let assetId = 0xFFFFFFFF;
    if (n.kind === "text") {
      op = OP_TEXT;
      sid = addStr(n.text);
    } else if (n.kind === "input") {
      op = OP_INPUT;
      sid = addStr(n.text);
    } else if (n.kind === "img") {
      op = OP_IMAGE;
      sid = addStr(n.text);
      if (inlineAssetByNode.has(n)) {
        assetId = inlineAssetByNode.get(n);
      } else {
        const foundId = assetUrlToId.get(n.src);
        if (foundId !== undefined && foundId >= 0) assetId = foundId;
      }
      if (assetId === 0xFFFFFFFF) continue; // skip unresolved images (no dark fallback boxes)
    } else if (n.kind === "media") {
      op = OP_MEDIA_SLOT;
      flags |= CZML_FLAG_MEDIA;
      const foundId = assetUrlToId.get(n.src);
      if (foundId !== undefined && foundId >= 0) assetId = foundId;
      aid = addAction(ACT_MEDIA_PLAY, id, 0, addStr(n.href));
    }
    if (n.href && n.kind !== "media") {
      aid = addAction(ACT_NAV_URL, 0, 0, addStr(n.href));
    }

    nodes.push({
      id,
      op,
      flags: nf,
      x: n.x | 0,
      y: n.y | 0,
      w: n.w | 0,
      h: n.h | 0,
      color: (n.color >>> 0),
      color2: (n.color2 >>> 0),
      radius: Math.max(0, Math.min(65535, n.radius | 0)),
      sw: Math.max(0, Math.min(65535, n.bw | 0)),
      fs: Math.max(0, Math.min(65535, n.fs | 0)),
      sid: sid >>> 0,
      assetId: assetId >>> 0,
      actId: aid >>> 0,
    });
    if (!n.sticky && n.y + n.h > contentH) contentH = n.y + n.h;
  }

  const sections = [];
  let secCount = 0;

  if (strSpans.length > 0) {
    const hdr = Buffer.alloc(9);
    hdr.writeUInt8(SEC_STRINGS, 0);
    hdr.writeUInt32LE(strSpans.length, 1);
    hdr.writeUInt32LE(strOff, 5);
    const spBuf = Buffer.alloc(strSpans.length * 8);
    strSpans.forEach((sp, idx) => {
      spBuf.writeUInt32LE(sp.off, idx * 8);
      spBuf.writeUInt32LE(sp.len, idx * 8 + 4);
    });
    sections.push(hdr, spBuf, ...strBufs);
    secCount++;
  }

  if (assets.length > 0) {
    const hdr = Buffer.alloc(9);
    hdr.writeUInt8(SEC_ASSETS, 0);
    hdr.writeUInt32LE(assets.length, 1);
    hdr.writeUInt32LE(assetBlobOff, 5);
    const ab = Buffer.alloc(assets.length * 20);
    assets.forEach((a, idx) => {
      const o = idx * 20;
      ab.writeBigUInt64LE(a.hash, o);
      ab.writeUInt8(a.kind, o + 8);
      ab.writeUInt8(0, o + 9);
      ab.writeUInt16LE(0, o + 10);
      ab.writeUInt32LE(a.dataOff >>> 0, o + 12);
      ab.writeUInt32LE(a.dataLen >>> 0, o + 16);
    });
    sections.push(hdr, ab, ...assetBlobs);
    secCount++;
  }

  if (actions.length > 0) {
    const hdr = Buffer.alloc(5);
    hdr.writeUInt8(SEC_ACTIONS, 0);
    hdr.writeUInt32LE(actions.length, 1);
    const ab = Buffer.alloc(actions.length * 16);
    actions.forEach((a, idx) => {
      const o = idx * 16;
      ab.writeUInt8(a.op, o);
      ab.writeUInt32LE(a.target >>> 0, o + 4);
      ab.writeUInt32LE(a.val >>> 0, o + 8);
      ab.writeUInt32LE(a.strId >>> 0, o + 12);
    });
    sections.push(hdr, ab);
    secCount++;
  }

  if (nodes.length > 0) {
    const hdr = Buffer.alloc(5);
    hdr.writeUInt8(SEC_NODES, 0);
    hdr.writeUInt32LE(nodes.length, 1);
    const nb = Buffer.alloc(nodes.length * 52);
    nodes.forEach((n, idx) => {
      const o = idx * 52;
      nb.writeUInt32LE(n.id, o);
      nb.writeUInt8(n.op, o + 4);
      nb.writeUInt8(0, o + 5);
      nb.writeUInt16LE(n.flags, o + 6);
      nb.writeInt32LE(n.x, o + 8);
      nb.writeInt32LE(n.y, o + 12);
      nb.writeInt32LE(n.w, o + 16);
      nb.writeInt32LE(n.h, o + 20);
      nb.writeUInt32LE(n.color, o + 24);
      nb.writeUInt32LE(n.color2, o + 28);
      nb.writeUInt16LE(n.radius, o + 32);
      nb.writeUInt16LE(n.sw, o + 34);
      nb.writeUInt16LE(n.fs, o + 36);
      nb.writeUInt16LE(0, o + 38);
      nb.writeUInt32LE(n.sid, o + 40);
      nb.writeUInt32LE(n.assetId, o + 44);
      nb.writeUInt32LE(n.actId, o + 48);
    });
    sections.push(hdr, nb);
    secCount++;
  }

  let payload = Buffer.concat(sections);
  let wire = payload;
  if (payload.length >= 64) {
    const z = zlib.deflateSync(payload, { level: 6 });
    if (z.length < payload.length) {
      wire = z;
      flags |= CZML_FLAG_ZLIB;
    }
  }
  const csum = Number(xxh64(wire, CZML_SEED) & 0xffffffffn) >>> 0;
  const header = Buffer.alloc(32);
  header.writeUInt32LE(CZML_MAGIC, 0);
  header.writeUInt16LE(CZML_VERSION, 4);
  header.writeUInt16LE(flags, 6);
  header.writeUInt32LE(pageId >>> 0, 8);
  header.writeUInt16LE(vw, 12);
  header.writeUInt16LE(vh, 14);
  header.writeUInt32LE(contentH >>> 0, 16);
  header.writeUInt16LE(secCount, 20);
  header.writeUInt16LE(0, 22);
  header.writeUInt32LE(wire.length, 24);
  header.writeUInt32LE(csum, 28);
  return { buf: Buffer.concat([header, wire]), nodeCount: nodes.length, assetCount: assets.length, rawBytes: payload.length, wireBytes: wire.length + 32 };
}

async function main() {
  const bin = findBrowser();
  const cdp = new CdpBrowser(bin);
  await cdp.start();
  let pageSeq = 1;

  const server = http.createServer(async (req, res) => {
    try {
      const u = new URL(req.url || "/", `http://127.0.0.1:${PORT}`);
      if (u.pathname === "/health") {
        res.writeHead(200, { "Content-Type": "application/json", "Connection": "close" });
        res.end(JSON.stringify({ ok: true, browser: path.basename(bin) }));
        return;
      }
      if (u.pathname === "/shutdown") {
        res.writeHead(200, { "Content-Type": "text/plain", "Connection": "close" });
        res.end("bye");
        setTimeout(shutdown, 40);
        return;
      }
      if (u.pathname === "/czml") {
        const targetUrl = u.searchParams.get("url") || "";
        if (!targetUrl.trim()) {
          res.writeHead(400, { "Content-Type": "text/plain", "Connection": "close", "X-CZML-Error": "Missing URL" });
          res.end("Missing URL");
          return;
        }
        const vw = Math.max(240, Math.min(1920, Number(u.searchParams.get("w") || 460)));
        const vh = Math.max(240, Math.min(1600, Number(u.searchParams.get("h") || 760)));
        const chk = await checkUrlAllowed(targetUrl);
        if (!chk.ok) {
          res.writeHead(403, { "Content-Type": "text/plain", "Connection": "close", "X-CZML-Error": encodeURIComponent(chk.reason) });
          res.end(chk.reason);
          return;
        }
        const dom = await cdp.extractPage(chk.url, vw, vh);
        const enc = await encodeCzml(dom, pageSeq++, vw, vh);
        res.writeHead(200, {
          "Content-Type": "application/x-czml",
          "Content-Length": enc.buf.length,
          "Connection": "close",
          "X-CZML-Nodes": String(enc.nodeCount),
          "X-CZML-Assets": String(enc.assetCount),
          "X-CZML-Raw-Bytes": String(enc.rawBytes),
          "X-CZML-Title": encodeURIComponent(dom.title || ""),
          "X-CZML-Final-Url": encodeURIComponent(dom.finalUrl || chk.url),
          "X-CZML-Bg": String((dom.bg >>> 0).toString(16)),
        });
        res.end(enc.buf);
        return;
      }
      res.writeHead(404, { "Connection": "close" });
      res.end("Not Found");
    } catch (err) {
      const msg = String((err && err.message) || err).slice(0, 180);
      const isBlocked = /anti-bot|blocked/i.test(msg);
      const isUpstream = /Navigation|unreachable|TLS|empty content|timeout|CDP/i.test(msg);
      const code = isBlocked ? 403 : (isUpstream ? 502 : 500);
      res.writeHead(code, { "Content-Type": "text/plain", "Connection": "close", "X-CZML-Error": encodeURIComponent(msg) });
      res.end(msg);
    }
  });

  server.listen(PORT, "127.0.0.1", () => {
    console.log(`[czml-proxy] Listening on http://127.0.0.1:${PORT} (browser=${path.basename(bin)})`);
  });

  const shutdown = () => {
    server.close();
    cdp.close();
    process.exit(0);
  };
  if (PARENT_PID > 0) {
    setInterval(() => {
      try { process.kill(PARENT_PID, 0); } catch { shutdown(); }
    }, 2000).unref();
  }
  process.on("SIGINT", shutdown);
  process.on("SIGTERM", shutdown);
  process.on("unhandledRejection", (e) => console.error("[czml-proxy] unhandledRejection:", e));
  process.on("uncaughtException", (e) => console.error("[czml-proxy] uncaughtException:", e));
  process.on("exit", () => cdp.close());
}

main().catch((e) => {
  console.error("[czml-proxy] fatal:", e);
  process.exit(1);
});
