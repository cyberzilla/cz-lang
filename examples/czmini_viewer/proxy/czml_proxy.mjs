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

const ACT_NAV_URL = 5;
const ACT_MEDIA_PLAY = 6;

const ASSET_PNG = 1;
const ASSET_JPEG = 2;
const ASSET_BMP = 3;

const MAX_ASSETS_PER_PAGE = 18;
const MAX_ASSET_BYTES = 180 * 1024;
const MAX_NODES = 1200;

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
  if (!/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(s)) {
    if (s.startsWith("127.") || s.startsWith("localhost")) s = "http://" + s;
    else s = "https://" + s;
  }
  return s;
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
    this.userDir = fs.mkdtempSync(path.join(os.tmpdir(), "czml_proxy_"));
    this.proc = null;
    this.nextId = 1;
    this.ws = null;
    this.pending = new Map();
    this.queue = Promise.resolve();
  }

  async start() {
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
    const deadline = Date.now() + 10000;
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
    if (!ver) throw new Error("CDP startup timed out");

    await new Promise((resolve, reject) => {
      const ws = new WebSocket(ver);
      this.ws = ws;
      ws.addEventListener("open", () => resolve());
      ws.addEventListener("error", (e) => reject(e));
      ws.addEventListener("message", (ev) => {
        const msg = JSON.parse(String(ev.data));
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
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  async extractPage(url, vw, vh) {
    const task = async () => {
      await this.send("Emulation.setDeviceMetricsOverride", {
        width: vw,
        height: vh,
        deviceScaleFactor: 1,
        mobile: false,
      });
      await this.send("Page.navigate", { url }, 12000).catch(() => {});

      // Wait intelligently for SPA hydration (YouTube, Reddit, X, etc.) up to ~5s
      const isHeavySpa = /youtube\.com|youtu\.be|reddit\.com|x\.com|twitter\.com|instagram\.com/i.test(url);
      const maxWait = isHeavySpa ? 5000 : 2400;
      const start = Date.now();
      while (Date.now() - start < maxWait) {
        await new Promise((r) => setTimeout(r, 350));
        try {
          const chk = await this.send("Runtime.evaluate", {
            expression: `(() => {
              const rs = document.readyState;
              const txt = (document.body && document.body.innerText) ? document.body.innerText.trim().length : 0;
              const yt = document.querySelectorAll('ytd-rich-item-renderer, ytm-video-with-context-renderer, ytm-compact-video-renderer, ytd-video-renderer').length;
              const ytImg = document.querySelectorAll('img[src*="ytimg.com"], img[src*="i9.ytimg.com"]').length;
              return { rs, txt, yt, ytImg };
            })()`,
            returnByValue: true,
          }, 2000);
          const v = chk && chk.result ? chk.result.value : null;
          if (!v) continue;
          if (isHeavySpa) {
            if (v.yt >= 2 && v.txt >= 120 && (v.ytImg >= 2 || (Date.now() - start) >= 3500)) {
              await new Promise((r) => setTimeout(r, 450));
              break;
            }
          } else if (v.rs === "complete" && v.txt >= 40) {
            break;
          }
        } catch {}
      }

      // Avoid passing huge DOM loops inside createRange() — cap text-node range checks strictly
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
        const bodyBg = document.body ? parseColor(getComputedStyle(document.body).backgroundColor) : 0;
        const htmlBg = document.documentElement ? parseColor(getComputedStyle(document.documentElement).backgroundColor) : 0;
        const out = {
          title: document.title || '',
          bg: bodyBg || htmlBg || 0xFFFFFFFF,
          contentH: Math.max(document.documentElement.scrollHeight || 0, document.body ? document.body.scrollHeight : 0, ${vh}),
          nodes: []
        };
        const sy = window.scrollY || 0;
        const push = (n) => { if (out.nodes.length < maxNodes) out.nodes.push(n); };
        let visited = 0;
        const maxVisit = 5000;

        // Recursive DOM + Shadow DOM walker with clip-bounds and sr-only/mask-icon filtering
        const walk = (node, depth, inheritHref, inheritSticky, clip) => {
          if (!node || depth > 32 || out.nodes.length >= maxNodes || visited++ > maxVisit) return;
          if (node.nodeType === 1) {
            const tag = node.tagName;
            if (tag === 'SCRIPT' || tag === 'STYLE' || tag === 'NOSCRIPT' || tag === 'META' || tag === 'LINK' || tag === 'PATH') return;
            const st = getComputedStyle(node);
            if (st.display === 'none' || st.visibility === 'hidden' || parseFloat(st.opacity) < 0.05) return;
            const r = node.getBoundingClientRect();
            // Skip screen-reader-only / clipped 1px hidden elements (e.g. Wikipedia Vector 2022 icon labels)
            if (tag !== 'BODY' && tag !== 'HTML') {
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
            const sticky = (inheritSticky || st.position === 'fixed' || st.position === 'sticky') ? 1 : 0;
            const href = (tag === 'A' && node.href) ? node.href : inheritHref;
            const bg = parseColor(st.backgroundColor);
            const br = parseColor(st.borderTopColor);
            const bw = Math.round(parseFloat(st.borderTopWidth) || 0);
            const rad = Math.min(200, Math.round(parseFloat(st.borderTopLeftRadius) || 0));
            const isMaskIcon = (st.maskImage && st.maskImage !== 'none') || (st.webkitMaskImage && st.webkitMaskImage !== 'none');

            // Propagate horizontal clip bounds for scrollable chip/tab bars
            let nextClip = clip;
            if (hasBox && w >= 20 && !sticky && (st.overflowX === 'hidden' || st.overflowX === 'clip' || st.overflowX === 'auto' || st.overflowX === 'scroll')) {
              nextClip = {
                x0: Math.max(clip.x0, x),
                x1: Math.min(clip.x1, x + w),
              };
            }
            const inHorizClip = (x + w > clip.x0 + 2 && x < clip.x1 - 2);

            if (hasBox && inHorizClip) {
              if (tag === 'VIDEO') {
                push({ kind: 'media', x, y, w, h, color: 0xFF0F172A, color2: 0xFF334155, radius: rad, bw: 1, fs: 0, bold: 0, sticky, text: '', href: node.currentSrc || node.poster || href, src: rewriteImgUrl(node.poster || '') });
                return;
              } else if (tag === 'IMG') {
                const src = rewriteImgUrl(node.currentSrc || node.src || node.getAttribute('data-src') || '');
                const sl = src.toLowerCase();
                if (src && w >= 12 && h >= 12 && !sl.startsWith('data:image/svg') && !sl.split('?')[0].endsWith('.svg')) {
                  push({ kind: 'img', x, y, w, h, color: bg, color2: 0, radius: rad, bw: 0, fs: 0, bold: 0, sticky, text: node.alt || '', href, src });
                }
                return;
              } else if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT') {
                const itype = (node.type || '').toLowerCase();
                if (itype === 'hidden') return;
                const isBtn = (itype === 'submit' || itype === 'button');
                // Preserve real transparent CSS backgrounds on textareas/inputs (e.g. Google search box!)
                const finalBg = isBtn ? (bg || 0xFF303134) : bg;
                const finalBr = isBtn ? (br || 0) : ((bw > 0) ? br : 0);
                const finalBw = (finalBr >>> 24) > 0 ? bw : 0;
                if ((finalBg >>> 24) > 0 || finalBw > 0) {
                  push({ kind: isBtn ? 'rect' : 'input', x, y, w, h, color: finalBg, color2: finalBr, radius: rad, bw: finalBw, fs: 13, bold: 0, sticky, text: '', href: '' });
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
                // Capture large SVG logos (like Google wordmark!) via CDP clip screenshot
                if (w >= 48 && h >= 18 && w <= 420 && h <= 180) {
                  push({ kind: 'svg', x, y, w, h, color: 0, color2: 0, radius: 0, bw: 0, fs: 0, bold: 0, sticky, text: '', href, src: '' });
                }
                return;
              } else if (!isMaskIcon && tag !== 'BODY' && tag !== 'HTML' && ((bg >>> 24) > 0 || (bw > 0 && (br >>> 24) > 0))) {
                if (!(w >= ${vw} - 2 && h >= 1200 && bg === out.bg)) {
                  push({ kind: 'rect', x, y, w, h, color: bg, color2: br, radius: rad, bw, fs: 0, bold: 0, sticky, text: '', href });
                }
              }
            }

            if (tag === 'SVG' || tag === 'svg') return;
            if (node.shadowRoot) {
              for (const ch of node.shadowRoot.childNodes) walk(ch, depth + 1, href, sticky, nextClip);
            }
            for (const ch of node.childNodes) walk(ch, depth + 1, href, sticky, nextClip);
          } else if (node.nodeType === 3) {
            const raw = (node.nodeValue || '').replace(/\\s+/g, ' ').trim();
            if (!raw) return;
            const par = node.parentElement;
            if (!par) return;
            const pst = getComputedStyle(par);
            if (pst.display === 'none' || pst.visibility === 'hidden') return;
            const rng = document.createRange();
            rng.selectNodeContents(node);
            const rects = rng.getClientRects();
            if (!rects.length) return;
            const r = rects[0];
            if (r.width < 1 || r.height < 1) return;
            const tx = Math.round(r.left);
            const tw = Math.round(r.width);
            if (tx + tw <= clip.x0 + 2 || tx >= clip.x1 - 2) return;
            const fw = parseInt(pst.fontWeight, 10) || 400;
            push({
              kind: 'text',
              x: tx,
              y: Math.round(r.top + (inheritSticky || pst.position === 'fixed' ? 0 : sy)),
              w: tw,
              h: Math.round(r.height),
              color: parseColor(pst.color) || 0xFF0F172A,
              color2: 0,
              radius: 0,
              bw: 0,
              fs: Math.max(10, Math.min(34, Math.round(parseFloat(pst.fontSize) || 14))),
              bold: fw >= 600 ? 1 : 0,
              sticky: (inheritSticky || pst.position === 'fixed' || pst.position === 'sticky') ? 1 : 0,
              text: raw.slice(0, 260),
              href: inheritHref
            });
          }
        };

        if (document.body) walk(document.body, 0, '', 0, { x0: 0, x1: ${vw} });
        let mh = out.contentH;
        for (const n of out.nodes) { if (!n.sticky && n.y + n.h > mh) mh = n.y + n.h; }
        out.contentH = mh;
        return out;
      })()`;

      const res = await this.send("Runtime.evaluate", { expression: expr, returnByValue: true }, 6000);
      if (res.exceptionDetails) {
        throw new Error(res.exceptionDetails.text || "DOM extract failed");
      }
      const page = res.result.value;

      // Capture up to 3 visible large SVG elements (e.g. Google/Wikipedia wordmark logos) as inline PNGs!
      let svgDone = 0;
      for (const n of page.nodes || []) {
        if (n.kind !== "svg" || svgDone >= 3) continue;
        if (n.x < 0 || n.y < 0 || n.y > vh) continue;
        try {
          const shot = await this.send("Page.captureScreenshot", {
            format: "png",
            clip: { x: n.x, y: n.y, width: n.w, height: n.h, scale: 1 },
          }, 3000);
          if (shot && shot.data) {
            const pngBuf = Buffer.from(shot.data, "base64");
            if (pngBuf.length > 0 && pngBuf.length <= MAX_ASSET_BYTES) {
              n.kind = "img";
              n.inlinePng = pngBuf;
              svgDone++;
            }
          }
        } catch {}
      }
      page.nodes = (page.nodes || []).filter((n) => n.kind !== "svg");
      return page;
    };
    const next = this.queue.then(task, task);
    this.queue = next.catch(() => {});
    return next;
  }

  close() {
    try { if (this.ws) this.ws.close(); } catch {}
    // Force hard termination of entire Chromium process tree when proxy dies
    try { if (this.proc && this.proc.pid) {
      if (process.platform === "win32") spawn("taskkill", ["/pid", String(this.proc.pid), "/T", "/F"], { stdio: "ignore" });
      else this.proc.kill("SIGKILL");
    } } catch {}
    try { fs.rmSync(this.userDir, { recursive: true, force: true }); } catch {}
  }
}

async function fetchImageAsset(rawUrl) {
  if (!rawUrl || (!rawUrl.startsWith("http://") && !rawUrl.startsWith("https://"))) return null;
  const chk = await checkUrlAllowed(rawUrl);
  if (!chk.ok) return null;
  try {
    const ctrl = new AbortController();
    const t = setTimeout(() => ctrl.abort(), 4500);
    const res = await fetch(chk.url, { signal: ctrl.signal, redirect: "follow" });
    clearTimeout(t);
    if (!res.ok) return null;
    const ct = (res.headers.get("content-type") || "").toLowerCase();
    const arr = Buffer.from(await res.arrayBuffer());
    if (arr.length === 0 || arr.length > MAX_ASSET_BYTES) return null;
    let kind = 0;
    if (ct.includes("png") || (arr.length >= 8 && arr[0] === 0x89 && arr[1] === 0x50)) kind = ASSET_PNG;
    else if (ct.includes("jpeg") || ct.includes("jpg") || (arr.length >= 2 && arr[0] === 0xff && arr[1] === 0xd8)) kind = ASSET_JPEG;
    else if (ct.includes("bmp") || (arr.length >= 2 && arr[0] === 0x42 && arr[1] === 0x4d)) kind = ASSET_BMP;
    else return null;
    return { kind, bytes: arr, hash: xxh64(arr, IMG_SEED) };
  } catch {
    return null;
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

  // Deduplicate & fetch inline PNG/JPEG/BMP assets
  const assetUrlToId = new Map();
  const assets = [];
  const assetBlobs = [];
  let assetBlobOff = 0;
  // Prioritize visible large images (e.g. hero photos & top video thumbnails) over tiny/offscreen ones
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
  const wantedUrls = imgCandidates.slice(0, MAX_ASSETS_PER_PAGE).map((c) => c.u);
  for (const u of wantedUrls) assetUrlToId.set(u, -1);
  const fetched = await Promise.all(wantedUrls.map(async (u) => ({ u, asset: await fetchImageAsset(u) })));
  for (const item of fetched) {
    if (!item.asset) continue;
    const idx = assets.length;
    assets.push({
      hash: item.asset.hash,
      kind: item.asset.kind,
      dataOff: assetBlobOff,
      dataLen: item.asset.bytes.length,
    });
    assetBlobs.push(item.asset.bytes);
    assetBlobOff += item.asset.bytes.length;
    assetUrlToId.set(item.u, idx);
  }
  // Attach inline SVG->PNG snapshots
  const inlineAssetByNode = new Map();
  for (const n of page.nodes || []) {
    if (n.inlinePng && assets.length < MAX_ASSETS_PER_PAGE) {
      const idx = assets.length;
      assets.push({
        hash: xxh64(n.inlinePng, IMG_SEED),
        kind: ASSET_PNG,
        dataOff: assetBlobOff,
        dataLen: n.inlinePng.length,
      });
      assetBlobs.push(n.inlinePng);
      assetBlobOff += n.inlinePng.length;
      inlineAssetByNode.set(n, idx);
    }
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
      if (u.pathname === "/czml") {
        const targetUrl = u.searchParams.get("url") || "";
        const vw = Math.max(240, Math.min(1920, Number(u.searchParams.get("w") || 460)));
        const vh = Math.max(240, Math.min(1600, Number(u.searchParams.get("h") || 760)));
        const chk = await checkUrlAllowed(targetUrl);
        if (!chk.ok) {
          res.writeHead(403, { "Content-Type": "text/plain", "Connection": "close" });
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
          "X-CZML-Bg": String((dom.bg >>> 0).toString(16)),
        });
        res.end(enc.buf);
        return;
      }
      res.writeHead(404, { "Connection": "close" });
      res.end("Not Found");
    } catch (err) {
      res.writeHead(500, { "Content-Type": "text/plain", "Connection": "close" });
      res.end(String(err.message || err));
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
  process.on("SIGINT", shutdown);
  process.on("SIGTERM", shutdown);
  process.on("exit", () => cdp.close());
}

main().catch((e) => {
  console.error("[czml-proxy] fatal:", e);
  process.exit(1);
});
