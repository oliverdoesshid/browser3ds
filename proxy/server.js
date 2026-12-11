/*
 * server.js - a small reader proxy for browser3ds.
 *
 * The console asks:  GET /?url=https%3A%2F%2Fexample.com%2Fpage
 * and gets clean HTML of the main article. The pictures in that HTML point
 * back here:
 *                    GET /img.jpg?u=https%3A%2F%2Fexample.com%2Fphoto.jpg
 * and the answer is a JPEG of at most 480 pixels wide, so the console
 * decodes less. Without sharp the picture comes through unchanged.
 *
 * Run:
 *   npm install
 *   npm start                    (port 8080, or PORT=...)
 *   ALLOW_PRIVATE=1 npm start    (lets it read localhost, for a test)
 *
 * node:http is enough: no web framework. Readability finds the article and
 * linkedom gives it a small DOM. The proxy is not a browser: it does not
 * run scripts. Pages that build their text with scripts come back thin.
 */
import http from 'node:http';
import { lookup } from 'node:dns/promises';
import { Readability } from '@mozilla/readability';
import { parseHTML } from 'linkedom';

/* sharp is optional: the resize is nice to have, not a must. */
let sharp = null;
try {
  sharp = (await import('sharp')).default;
} catch {
  sharp = null;
}

const UA =
  'Mozilla/5.0 (Nintendo 3DS) browser3ds-reader/1.0 (+https://github.com/)';
const PAGE_MAX = 3 * 1024 * 1024;
const IMG_MAX = 4 * 1024 * 1024;
const IMG_WIDTH = 480;
const FETCH_MS = 15000;
const ALLOW_PRIVATE = process.env.ALLOW_PRIVATE === '1';
const PORT = Number(process.env.PORT || 8080);

/* ---- small helpers ---------------------------------------------------- */

function originOf(req) {
  const proto =
    (req.headers['x-forwarded-proto'] || '').split(',')[0].trim() ||
    (req.socket.encrypted ? 'https' : 'http');
  const host = req.headers.host || 'localhost';
  return `${proto}://${host}`;
}

function privateV4(ip) {
  const p = ip.split('.').map(Number);
  if (p.length !== 4 || p.some((n) => !Number.isInteger(n))) return false;
  const [a, b] = p;
  return (
    a === 10 ||
    a === 127 ||
    a === 0 ||
    (a === 169 && b === 254) ||
    (a === 172 && b >= 16 && b <= 31) ||
    (a === 192 && b === 168) ||
    a >= 224
  );
}

function privateIp(ip) {
  const s = String(ip).toLowerCase();
  if (s.startsWith('::ffff:')) return privateV4(s.slice(7));
  if (s === '::1' || s === '::') return true;
  if (s.startsWith('fc') || s.startsWith('fd')) return true; /* unique local */
  if (s.startsWith('fe80')) return true; /* link local */
  return privateV4(s);
}

/* Only http and https, and not a machine behind the proxy. */
async function safeTarget(raw) {
  let u;
  try {
    u = new URL(raw);
  } catch {
    return { error: 'that is not an address' };
  }
  if (u.protocol !== 'http:' && u.protocol !== 'https:')
    return { error: 'only http and https' };
  if (ALLOW_PRIVATE) return { url: u };
  const host = u.hostname.toLowerCase();
  if (host === 'localhost' || host.endsWith('.localhost') || host.endsWith('.local'))
    return { error: 'that host is not public' };
  if (/^[0-9.]+$/.test(host)) {
    if (privateV4(host)) return { error: 'that host is not public' };
    return { url: u };
  }
  try {
    const list = await lookup(host, { all: true });
    if (!list.length) return { error: 'that host does not resolve' };
    for (const a of list)
      if (privateIp(a.address)) return { error: 'that host is not public' };
  } catch {
    return { error: 'that host does not resolve' };
  }
  return { url: u };
}

/* Follow redirects by hand, so every hop passes the same check. */
async function follow(url, init, hops = 5) {
  let current = url;
  for (let i = 0; i < hops; i++) {
    const res = await fetch(current, { ...init, redirect: 'manual' });
    if (res.status >= 300 && res.status < 400) {
      const loc = res.headers.get('location');
      if (!loc) return { res, finalUrl: current };
      let next;
      try {
        next = new URL(loc, current).href;
      } catch {
        return { error: 'bad redirect' };
      }
      const check = await safeTarget(next);
      if (check.error) return { error: check.error };
      current = next;
      continue;
    }
    return { res, finalUrl: current };
  }
  return { error: 'too many redirects' };
}

/* Read a body, and stop as soon as it passes the cap. */
async function readBody(res, max) {
  if (!res.body) return { buf: Buffer.alloc(0) };
  const reader = res.body.getReader();
  const parts = [];
  let total = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    total += value.byteLength;
    if (total > max) {
      await reader.cancel();
      return { tooBig: true };
    }
    parts.push(value);
  }
  return { buf: Buffer.concat(parts.map((p) => Buffer.from(p))) };
}

async function fetchCapped(url, max, accept) {
  const got = await follow(url, {
    headers: { 'user-agent': UA, accept },
    signal: AbortSignal.timeout(FETCH_MS)
  });
  if (got.error) return { error: got.error };
  const res = got.res;
  if (!res.ok) return { res, finalUrl: got.finalUrl };
  const said = Number(res.headers.get('content-length') || 0);
  if (said > max) {
    await res.body?.cancel();
    return { res, finalUrl: got.finalUrl, tooBig: true };
  }
  const body = await readBody(res, max);
  if (body.tooBig) return { res, finalUrl: got.finalUrl, tooBig: true };
  return { res, finalUrl: got.finalUrl, buf: body.buf };
}

function absolute(base, href) {
  try {
    const u = new URL(href, base);
    if (u.protocol !== 'http:' && u.protocol !== 'https:') return null;
    return u.href;
  } catch {
    return null;
  }
}

function esc(s) {
  return String(s).replace(/[&<>"]/g, (c) => ({
    '&': '&amp;',
    '<': '&lt;',
    '>': '&gt;',
    '"': '&quot;'
  })[c]);
}

/* Make the article stand on its own: every link absolute, every picture
 * through this proxy, and no scripts or menus. */
function clean(doc, origin, pageUrl) {
  for (const el of doc.querySelectorAll(
    'script, style, noscript, iframe, object, embed, form, nav, aside, footer, dialog'
  ))
    el.remove();

  for (const img of doc.querySelectorAll('img')) {
    const src =
      img.getAttribute('src') ||
      img.getAttribute('data-src') ||
      img.getAttribute('data-original') ||
      (img.getAttribute('srcset') || '').split(',')[0].trim().split(/\s+/)[0];
    const abs = src ? absolute(pageUrl, src) : null;
    if (!abs) {
      img.remove();
      continue;
    }
    img.setAttribute('src', `${origin}/img.jpg?u=${encodeURIComponent(abs)}`);
    for (const k of ['srcset', 'data-src', 'data-original', 'loading'])
      img.removeAttribute(k);
  }

  for (const a of doc.querySelectorAll('a')) {
    const href = a.getAttribute('href');
    if (!href) continue;
    const abs = absolute(pageUrl, href);
    if (abs) a.setAttribute('href', abs);
    else a.removeAttribute('href');
  }

  for (const el of doc.querySelectorAll('[style]')) {
    const st = el.getAttribute('style').toLowerCase();
    if (st.includes('display:none') || st.includes('display: none'))
      el.remove();
  }
}

/* The part of the page with the most words, when Readability finds none. */
function biggestPart(doc) {
  let best = doc.body;
  let bestLen = (doc.body?.textContent || '').length;

  for (const el of doc.querySelectorAll('article, main, [role="main"], .content, #content')) {
    const len = (el.textContent || '').length;
    if (len > bestLen) {
      best = el;
      bestLen = len;
    }
  }
  return best;
}

async function readPage(target, origin) {
  const got = await fetchCapped(target.href, PAGE_MAX, 'text/html,application/xhtml+xml');
  if (got.error) return { status: 403, text: got.error };
  if (got.tooBig) return { status: 413, text: 'the page is too big' };
  if (!got.res.ok) return { status: got.res.status || 502, text: 'the site said no' };
  const type = (got.res.headers.get('content-type') || '').toLowerCase();
  if (!type.includes('html') && type !== '')
    return { status: 415, text: 'the answer is not a page' };

  const pageUrl = got.finalUrl || target.href;
  const charset = (type.match(/charset=([^;]+)/) || [])[1]?.trim() || 'utf-8';
  let html;
  try {
    html = new TextDecoder(charset).decode(got.buf);
  } catch {
    html = got.buf.toString('utf8');
  }

  const { document } = parseHTML(html);

  let title = document.title || target.host;
  let bodyHtml = '';
  try {
    const article = new Readability(document, { charThreshold: 80 }).parse();
    if (article && article.content) {
      const { document: d2 } = parseHTML(
        `<!doctype html><html><head><meta charset="utf-8"></head><body><div id="reader">${article.content}</div></body></html>`
      );
      clean(d2, origin, pageUrl);
      title = article.title || title;
      bodyHtml = d2.querySelector('#reader')?.innerHTML || '';
    }
  } catch {
    /* fall through to the plain part */
  }
  if (!bodyHtml) {
    const part = biggestPart(document);
    const { document: d3 } = parseHTML(
      `<!doctype html><html><head><meta charset="utf-8"></head><body><div id="reader">${part ? part.innerHTML : ''}</div></body></html>`
    );
    clean(d3, origin, pageUrl);
    bodyHtml = d3.querySelector('#reader')?.innerHTML || '';
  }
  if (!bodyHtml.trim())
    return { status: 422, text: 'no words on this page (it may need scripts)' };

  return {
    status: 200,
    html:
      `<!doctype html><html><head><meta charset="utf-8"><title>${esc(title)}</title></head>` +
      `<body>${bodyHtml}</body></html>`
  };
}

async function readImage(target) {
  const got = await follow(target.href, {
    headers: { 'user-agent': UA, accept: 'image/*' },
    signal: AbortSignal.timeout(12000)
  });
  if (got.error) return { status: 403 };
  const res = got.res;
  if (!res.ok) return { status: 502 };
  const type = (res.headers.get('content-type') || '').toLowerCase();
  if (!type.startsWith('image/')) return { status: 415 };
  const said = Number(res.headers.get('content-length') || 0);
  if (said > IMG_MAX) return { status: 413 };

  const body = await readBody(res, IMG_MAX);
  if (body.tooBig) return { status: 413 };
  const buf = body.buf;
  if (sharp) {
    try {
      const out = await sharp(buf, { limitInputPixels: 40_000_000 })
        .rotate()
        .resize({ width: IMG_WIDTH, withoutEnlargement: true })
        .jpeg({ quality: 72 })
        .toBuffer();
      return { status: 200, type: 'image/jpeg', body: out };
    } catch {
      /* a broken picture goes through as it came */
    }
  }
  return { status: 200, type, body: buf };
}

function send(res, status, type, body, cache) {
  res.writeHead(status, {
    'content-type': type,
    'cache-control': cache || 'no-store',
    'x-reader': 'browser3ds'
  });
  res.end(body);
}

const server = http.createServer(async (req, res) => {
  const here = new URL(req.url || '/', originOf(req));
  const origin = here.origin;

  if (req.method !== 'GET') {
    send(res, 405, 'text/plain; charset=utf-8', 'only GET\n');
    return;
  }

  if (here.pathname === '/health') {
    send(res, 200, 'text/plain; charset=utf-8', 'ok\n');
    return;
  }

  if ((here.pathname === '/img' || here.pathname === '/img.jpg')) {
    const raw = here.searchParams.get('u') || '';
    if (!raw || raw.length > 2048) {
      send(res, 400, 'text/plain; charset=utf-8', 'give ?u= with a picture address\n');
      return;
    }
    const target = await safeTarget(raw);
    if (target.error) {
      send(res, 403, 'text/plain; charset=utf-8', target.error + '\n');
      return;
    }
    try {
      const img = await readImage(target.url);
      if (img.status === 200 && img.body) {
        send(res, 200, img.type, img.body, 'public, max-age=3600');
        return;
      }
      send(res, img.status, 'text/plain; charset=utf-8', 'the picture did not load\n');
    } catch (e) {
      console.error('img', e);
      send(res, 502, 'text/plain; charset=utf-8', 'the picture did not load\n');
    }
    return;
  }

  if (here.pathname === '/' || here.pathname === '/reader') {
    const raw = here.searchParams.get('url') || '';
    if (!raw) {
      send(
        res,
        200,
        'text/plain; charset=utf-8',
        'browser3ds reader\n\nUse: /?url=https%3A%2F%2Fexample.com%2Fpage\n' +
          'In the browser settings file set: cloud=' + origin + '\n'
      );
      return;
    }
    if (raw.length > 2048) {
      send(res, 414, 'text/plain; charset=utf-8', 'that address is too long\n');
      return;
    }
    const target = await safeTarget(raw);
    if (target.error) {
      send(res, 403, 'text/plain; charset=utf-8', target.error + '\n');
      return;
    }
    try {
      const page = await readPage(target.url, origin);
      if (page.status === 200) {
        send(res, 200, 'text/html; charset=utf-8', page.html, 'public, max-age=300');
        return;
      }
      send(res, page.status, 'text/plain; charset=utf-8', (page.text || 'the page did not load') + '\n');
    } catch (e) {
      console.error('page', e);
      send(res, 502, 'text/plain; charset=utf-8', 'the page did not load\n');
    }
    return;
  }

  send(res, 404, 'text/plain; charset=utf-8', 'not here\n');
});

server.listen(PORT, () => {
  const sharpNote = sharp ? 'sharp' : 'no sharp: pictures stay as they are';
  console.log(`browser3ds reader on http://127.0.0.1:${PORT}/  (${sharpNote})`);
});
