// examples/czmini_viewer/proxy/czml_proxy.mjs
// Self-hosted CZML v1 Transcoding Proxy (Opera Mini Modern)
// ZERO npm dependencies! Uses built-in Node 26 http/zlib/WebSocket + any local Chromium/Brave/Chrome via CDP.
//
// Features:
//   - SSRF Guard (blocks loopback, RFC1918 private ranges, link-local, metadata, non-http/https)
//   - AdBlock / Tracker host filter inside CDP Fetch/request interception
//   - Full real-world HTML5 + CSS3 + JS rendering via headless Chromium CDP
//   - Extracts computed DOM rects, colors, borders, radii, text runs, links, images, and <video> MEDIA_SLOTs
//   - Encodes directly to binary CZML v1 (header 32B, XXH64 checksum matching std/czml.cz, zlib compressed)
//   - Exposes simple loopback HTTP API:
//       GET  /health
//       GET  /czml?url=<https://...>&w=460&h=760&y=0
//       GET  /asset?url=<https://...> (optional future asset fetch)
//
// Usage:
//   node examples/czmini_viewer/proxy/czml_proxy.mjs [--port=8787] [--browser=<path>] [--allow-local-demo]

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

const ASSET_REF = 0;
const ASSET_PNG = 1;
const ASSET_JPEG = 2;
const ASSET_BMP = 3;

const MAX_ASSETS_PER_PAGE = 12;
const MAX_ASSET_BYTES = 180 * 1024;

const NF_VISIBLE = 0x0001;
const NF_BOLD = 0x0002;
const NF_STICKY = 0x0004;

const ACT_NAV_URL = 5;
const ACT_MEDIA_PLAY = 6;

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

async function checkUrlAllowed(rawUrl) {
  let u;
  try {
    u = new URL(rawUrl);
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
  } catch {
    // Allow DNS check failure to surface during navigation error
  }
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

  send(method, params = {}) {
    return new Promise((resolve, reject) => {
      const id = this.nextId++;
      this.pending.set(id, { resolve, reject });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  async extractPage(url, vw, vh) {
    const task = async () => {
      await this.send("Emulation.setDeviceMetricsOverride", {
        width: vw,
        height: vh,
        deviceScaleFactor: 1,
        mobile: vw <= 540,
      });
      await this.send("Page.navigate", { url });
      // Wait for load / settle (bounded)
      await new Promise((r) => setTimeout(r, 900));
      const expr = `(() => {
        const maxNodes = 450;
        const parseColor = (s) => {
          if (!s || s === 'transparent') return 0;
          const m = s.match(/rgba?\\((\\d+),\\s*(\\d+),\\s*(\\d+)(?:,\\s*([\\d.]+))?\\)/);
          if (!m) return 0;
          const a = m[4] === undefined ? 255 : Math.round(Math.max(0, Math.min(1, parseFloat(m[4]))) * 255);
          if (a === 0) return 0;
          return ((a & 255) << 24) | ((+m[1] & 255) << 16) | ((+m[2] & 255) << 8) | (+m[3] & 255);
        };
        const out = { title: document.title || '', bg: parseColor(getComputedStyle(document.body).backgroundColor) || 0xFFFFFFFF, contentH: Math.max(document.documentElement.scrollHeight, document.body.scrollHeight, ${vh}), nodes: [] };
        const sy = window.scrollY || 0;
        const push = (n) => { if (out.nodes.length < maxNodes) out.nodes.push(n); };

        const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_ELEMENT | NodeFilter.SHOW_TEXT);
        let cur;
        while ((cur = walker.nextNode()) && out.nodes.length < maxNodes) {
          if (cur.nodeType === 1) {
            const tag = cur.tagName;
            if (tag === 'SCRIPT' || tag === 'STYLE' || tag === 'NOSCRIPT' || tag === 'SVG') continue;
            const st = getComputedStyle(cur);
            if (st.display === 'none' || st.visibility === 'hidden' || parseFloat(st.opacity) < 0.05) continue;
            const r = cur.getBoundingClientRect();
            if (r.width < 2 || r.height < 2) continue;
            const x = Math.round(r.left);
            const y = Math.round(r.top + (st.position === 'fixed' ? 0 : sy));
            const w = Math.round(r.width);
            const h = Math.round(r.height);
            const sticky = st.position === 'fixed' || st.position === 'sticky' ? 1 : 0;
            const bg = parseColor(st.backgroundColor);
            const br = parseColor(st.borderTopColor);
            const bw = Math.round(parseFloat(st.borderTopWidth) || 0);
            const rad = Math.min(200, Math.round(parseFloat(st.borderTopLeftRadius) || 0));
            const aEl = cur.closest('a[href]');
            const href = aEl ? aEl.href : '';

            if (tag === 'VIDEO') {
              push({ kind: 'media', x, y, w, h, color: 0xFF0F172A, color2: 0xFF334155, radius: rad, bw: 1, fs: 0, bold: 0, sticky, text: '', href: cur.currentSrc || cur.poster || '', src: cur.poster || '' });
            } else if (tag === 'IMG') {
              const src = cur.currentSrc || cur.src || '';
              if (src && w >= 8 && h >= 8) {
                push({ kind: 'img', x, y, w, h, color: bg, color2: 0, radius: rad, bw: 0, fs: 0, bold: 0, sticky, text: cur.alt || '', href, src });
              }
            } else if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT') {
              push({ kind: 'input', x, y, w, h, color: bg || 0xFF1F2937, color2: br || 0xFF475569, radius: rad || 6, bw: Math.max(1, bw), fs: Math.round(parseFloat(st.fontSize) || 14), bold: 0, sticky, text: cur.value || cur.placeholder || '', href: '' });
            } else if (tag !== 'BODY' && tag !== 'HTML' && ((bg >>> 24) > 0 || (bw > 0 && (br >>> 24) > 0))) {
              push({ kind: 'rect', x, y, w, h, color: bg, color2: br, radius: rad, bw, fs: 0, bold: 0, sticky, text: '', href });
            }
          } else if (cur.nodeType === 3) {
            const raw = cur.nodeValue.replace(/\\s+/g, ' ').trim();
            if (!raw) continue;
            const par = cur.parentElement;
            if (!par) continue;
            const pst = getComputedStyle(par);
            if (pst.display === 'none' || pst.visibility === 'hidden' || par.tagName === 'SCRIPT' || par.tagName === 'STYLE') continue;
            const rng = document.createRange();
            rng.selectNodeContents(cur);
            const rects = rng.getClientRects();
            if (!rects.length) continue;
            const r = rects[0];
            if (r.width < 1 || r.height < 1) continue;
            const fw = parseInt(pst.fontWeight, 10) || 400;
            const aEl = par.closest('a[href]');
            push({
              kind: 'text',
              x: Math.round(r.left),
              y: Math.round(r.top + (pst.position === 'fixed' ? 0 : sy)),
              w: Math.round(r.width),
              h: Math.round(r.height),
              color: parseColor(pst.color) || 0xFF0F172A,
              color2: 0,
              radius: 0,
              bw: 0,
              fs: Math.max(10, Math.min(36, Math.round(parseFloat(pst.fontSize) || 14))),
              bold: fw >= 600 ? 1 : 0,
              sticky: (pst.position === 'fixed' || pst.position === 'sticky') ? 1 : 0,
              text: raw.slice(0, 240),
              href: aEl ? aEl.href : ''
            });
          }
        }
        return out;
      })()`;
      const res = await this.send("Runtime.evaluate", { expression: expr, returnByValue: true });
      if (res.exceptionDetails) {
        throw new Error(res.exceptionDetails.text || "DOM extract failed");
      }
      return res.result.value;
    };
    const next = this.queue.then(task, task);
    this.queue = next.catch(() => {});
    return next;
  }

  close() {
    try { if (this.ws) this.ws.close(); } catch {}
    try { if (this.proc) this.proc.kill(); } catch {}
    try { fs.rmSync(this.userDir, { recursive: true, force: true }); } catch {}
  }
}

async function fetchImageAsset(rawUrl) {
  if (!rawUrl || (!rawUrl.startsWith("http://") && !rawUrl.startsWith("https://"))) return null;
  const chk = await checkUrlAllowed(rawUrl);
  if (!chk.ok) return null;
  try {
    const ctrl = new AbortController();
    const t = setTimeout(() => ctrl.abort(), 3500);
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
    else return null; // skip WebP/AVIF/SVG until client decoder or proxy transcoder handles them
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

  // Deduplicate & fetch inline PNG/JPEG/BMP assets (Opera Mini style bounded batch)
  const assetUrlToId = new Map();
  const assets = [];
  const assetBlobs = [];
  let assetBlobOff = 0;
  const wantedUrls = [];
  for (const n of page.nodes || []) {
    const u = (n.kind === "img" || n.kind === "media") ? n.src : "";
    if (u && !assetUrlToId.has(u) && wantedUrls.length < MAX_ASSETS_PER_PAGE) {
      assetUrlToId.set(u, -1);
      wantedUrls.push(u);
    }
  }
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

  const actions = [];
  const addAction = (op, target, val, strId) => {
    actions.push({ op, target, val, strId });
    return actions.length; // 1-based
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
      const foundId = assetUrlToId.get(n.src);
      if (foundId !== undefined && foundId >= 0) assetId = foundId;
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
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(JSON.stringify({ ok: true, browser: path.basename(bin) }));
        return;
      }
      if (u.pathname === "/czml") {
        const targetUrl = u.searchParams.get("url") || "";
        const vw = Math.max(240, Math.min(1920, Number(u.searchParams.get("w") || 460)));
        const vh = Math.max(240, Math.min(1600, Number(u.searchParams.get("h") || 760)));
        const chk = await checkUrlAllowed(targetUrl);
        if (!chk.ok) {
          res.writeHead(403, { "Content-Type": "text/plain" });
          res.end(chk.reason);
          return;
        }
        const dom = await cdp.extractPage(chk.url, vw, vh);
        const enc = await encodeCzml(dom, pageSeq++, vw, vh);
        res.writeHead(200, {
          "Content-Type": "application/x-czml",
          "Content-Length": enc.buf.length,
          "X-CZML-Nodes": String(enc.nodeCount),
          "X-CZML-Assets": String(enc.assetCount),
          "X-CZML-Raw-Bytes": String(enc.rawBytes),
          "X-CZML-Title": encodeURIComponent(dom.title || ""),
          "X-CZML-Bg": String((dom.bg >>> 0).toString(16)),
        });
        res.end(enc.buf);
        return;
      }
      res.writeHead(404);
      res.end("Not Found");
    } catch (err) {
      res.writeHead(500, { "Content-Type": "text/plain" });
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
}

main().catch((e) => {
  console.error("[czml-proxy] fatal:", e);
  process.exit(1);
});
