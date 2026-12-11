# browser3ds reader proxy

A small service that turns a heavy page into clean HTML and small JPEGs for
the 3DS. The console asks it for a page; it fetches the page with modern TLS,
finds the article, drops the menus and scripts, and sends the pictures back
as JPEGs of at most 480 pixels wide.

The browser has a built-in reader (`r.jina.ai`). This proxy is the option for
people who want their own reader, with no shared service and no local PC.

## What it answers

| Request | Answer |
| --- | --- |
| `GET /?url=https%3A%2F%2Fexample.com%2Fpage` | The article as HTML: no scripts, no menus, no footer. Links are absolute. Pictures point at `/img.jpg`. |
| `GET /img.jpg?u=https%3A%2F%2Fexample.com%2Fa.jpg` | The picture as a JPEG, at most 480 pixels wide (with `sharp`). Without `sharp` the picture comes through unchanged. |
| `GET /health` | `ok` |

Limits: page 3 MB, picture 4 MB, 15 s for a page and 12 s for a picture.
Only `http` and `https`, and never a private address (localhost, 10.x,
192.168.x, ...). It follows up to 5 redirects and checks each one. The proxy
does not run scripts, so a page that builds its text with scripts comes back
thin.

## Run it on a PC

Node 18 or newer:

```sh
cd proxy
npm install
npm start
```

It listens on port 8080 (`PORT=9000 npm start` changes that). For a test with
a page on the same PC, allow private addresses:

```sh
ALLOW_PRIVATE=1 npm start
```

## Deploy it free

### Cloudflare Workers

`worker.js` does the same job with no npm packages. It uses HTMLRewriter, so
it has no Readability and no `sharp`: pictures keep their size and the browser
makes them fit.

```sh
npm i -g wrangler
cd proxy
wrangler deploy
```

The free plan allows 100,000 requests a day. A reader page uses one request
for the page and one for each picture.

### Render, Koyeb or Fly.io

Use this folder as the service. Build command `npm install`, start command
`npm start`. The service reads `PORT` from the platform. The free tiers sleep
after a time without use; the first request then takes longer.

## Point the browser at it

In `sdmc:/3ds/browser3ds/settings.txt` add one line:

```
cloud=https://your-reader.example.com
```

Use the base address only: the browser adds `?url=` itself. Then open a page
and touch CLOUD. The status line says "Cloud text: N lines, M links in X ms."
Touch CLOUD again for the real page. `about:settings` shows the reader in use
and has a link back to the built-in one.

## Notes

* The proxy is open to the internet. If you want it private, put it behind a
  secret path or a token check at your platform; the browser sends no login.
* `sharp` is optional. Without it the pictures are not resized, and the
  console does that work itself.
* The reader keeps the page's own links. A link to another page goes to the
  real site, not through the proxy, unless you touch CLOUD again.
* The page is read with the charset that the site sends, so an old
  `iso-8859-1` page keeps its letters.
