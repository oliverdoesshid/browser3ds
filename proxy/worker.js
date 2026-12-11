/*
 * worker.js - the reader proxy as a Cloudflare Worker.
 *
 * It does the same job as server.js, with no npm packages:
 *   GET /?url=https%3A%2F%2Fexample.com%2Fpage   clean HTML of the article
 *   GET /img.jpg?u=https%3A%2F%2Fexample.com%2Fa.jpg  the picture, unchanged
 *
 * HTMLRewriter drops scripts, styles and menus and sends every picture
 * through /img, so the console talks to this Worker only. The Worker has
 * no sharp, so pictures keep their size; the browser makes them fit.
 *
 * Deploy:
 *   npm i -g wrangler
 *   cd proxy
 *   wrangler deploy
 * Then set cloud=https://<name>.<you>.workers.dev in the browser settings.
 *
 * Free plan limits: 100,000 requests a day, 10 ms CPU for each request.
 * The fetch itself does not count as CPU time, so a reader page fits.
 */
const UA = 'Mozilla/5.0 (Nintendo 3DS) browser3ds-reader/1.0';
const PAGE_MAX = 3 * 1024 * 1024;
const IMG_MAX = 4 * 1024 * 1024;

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
  if (s.startsWith('fc') || s.startsWith('fd')) return true;
  if (s.startsWith('fe80')) return true;
  return privateV4(s);
}

/* Only http and https, and not a machine behind the Worker. */
function safeTarget(raw) {
  let u;
  try {
    u = new URL(raw);
  } catch {
    return { error: 'that is not an address' };
  }
  if (u.protocol !== 'http:' && u.protocol !== 'https:')
    return { error: 'only http and https' };
  const host = u.hostname.toLowerCase().replace(/^\[|\]$/g, '');
  if (host === 'localhost' || host.endsWith('.localhost') || host.endsWith('.local'))
    return { error: 'that host is not public' };
  if (/^[0-9.]+$/.test(host) && privateV4(host))
    return { error: 'that host is not public' };
  if (host.includes(':') && privateIp(host))
    return { error: 'that host is not public' };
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
      const check = safeTarget(next);
      if (check.error) return { error: check.error };
      current = next;
      continue;
    }
    return { res, finalUrl: current };
  }
  return { error: 'too many redirects' };
}

function text(status, body) {
  return new Response(body + '\n', {
    status,
    headers: { 'content-type': 'text/plain; charset=utf-8' }
  });
}

export default {
  async fetch(request) {
    const here = new URL(request.url);
    const origin = here.origin;

    if (request.method !== 'GET') return text(405, 'only GET');
    if (here.pathname === '/health') return text(200, 'ok');

    if ((here.pathname === '/img' || here.pathname === '/img.jpg')) {
      const raw = here.searchParams.get('u') || '';
      if (!raw || raw.length > 2048) return text(400, 'give ?u= with a picture address');
      const target = safeTarget(raw);
      if (target.error) return text(403, target.error);
      let got;
      try {
        got = await follow(target.url.href, {
          headers: { 'user-agent': UA, accept: 'image/*' }
        });
      } catch {
        return text(502, 'the picture did not load');
      }
      if (got.error) return text(403, got.error);
      const res = got.res;
      if (!res.ok) return text(502, 'the picture did not load');
      const type = (res.headers.get('content-type') || '').toLowerCase();
      if (!type.startsWith('image/')) return text(415, 'the answer is not a picture');
      const said = Number(res.headers.get('content-length') || 0);
      if (said > IMG_MAX) return text(413, 'the picture is too big');
      return new Response(res.body, {
        headers: {
          'content-type': type,
          'cache-control': 'public, max-age=3600',
          'x-reader': 'browser3ds'
        }
      });
    }

    if (here.pathname === '/' || here.pathname === '/reader') {
      const raw = here.searchParams.get('url') || '';
      if (!raw)
        return text(
          200,
          'browser3ds reader\n\nUse: /?url=https%3A%2F%2Fexample.com%2Fpage\n' +
            'In the browser settings file set: cloud=' + origin
        );
      if (raw.length > 2048) return text(414, 'that address is too long');
      const target = safeTarget(raw);
      if (target.error) return text(403, target.error);

      let got;
      try {
        got = await follow(target.url.href, {
          headers: { 'user-agent': UA, accept: 'text/html,application/xhtml+xml' },
          cf: { cacheTtl: 300, cacheEverything: true }
        });
      } catch {
        return text(502, 'the page did not load');
      }
      if (got.error) return text(403, got.error);
      const res = got.res;
      if (!res.ok) return text(res.status, 'the site said no');
      const type = (res.headers.get('content-type') || '').toLowerCase();
      if (!type.includes('html') && type !== '')
        return text(415, 'the answer is not a page');
      const said = Number(res.headers.get('content-length') || 0);
      if (said > PAGE_MAX) return text(413, 'the page is too big');

      const pageUrl = got.finalUrl || target.url.href;
      const rewrite = new HTMLRewriter()
        .on('script, style, noscript, iframe, object, embed, form, nav, aside, footer, header, dialog', {
          element(el) {
            el.remove();
          }
        })
        .on('img', {
          element(el) {
            const src =
              el.getAttribute('src') ||
              el.getAttribute('data-src') ||
              el.getAttribute('data-original') ||
              (el.getAttribute('srcset') || '').split(',')[0].trim().split(/\s+/)[0];
            let abs = null;
            try {
              abs = src ? new URL(src, pageUrl).href : null;
            } catch {
              abs = null;
            }
            if (!abs || !/^https?:/i.test(abs)) {
              el.remove();
              return;
            }
            el.setAttribute('src', origin + '/img.jpg?u=' + encodeURIComponent(abs));
            el.removeAttribute('srcset');
            el.removeAttribute('data-src');
            el.removeAttribute('data-original');
            el.removeAttribute('loading');
          }
        })
        .on('a', {
          element(el) {
            const href = el.getAttribute('href');
            if (!href) return;
            try {
              const abs = new URL(href, pageUrl);
              if (abs.protocol === 'http:' || abs.protocol === 'https:')
                el.setAttribute('href', abs.href);
              else el.removeAttribute('href');
            } catch {
              el.removeAttribute('href');
            }
          }
        });

      const out = rewrite.transform(res);
      return new Response(out.body, {
        headers: {
          'content-type': 'text/html; charset=utf-8',
          'cache-control': 'public, max-age=300',
          'x-reader': 'browser3ds'
        }
      });
    }

    return text(404, 'not here');
  }
};
