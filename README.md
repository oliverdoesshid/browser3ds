![Browser 3DS: a small, fast web browser for the New Nintendo 3DS and the New 2DS XL](docs/banner.png)

# Browser 3DS

A small web browser for the Nintendo 3DS. It downloads pages over HTTP and
HTTPS, then shows the text and the links. It is a text browser, in the style of
Lynx, not a full web engine.

![version](https://img.shields.io/badge/version-0.3.0-2b6cb0)
![platform](https://img.shields.io/badge/platform-New%203DS%20%7C%20New%202DS%20XL-2b6cb0)
![license](https://img.shields.io/badge/license-MIT-2b6cb0)

**This build is for the New 3DS and the New 2DS XL only.** The .cia file asks
the system for the New-model memory mode (124 MB of app memory), the 804 MHz
CPU speed and the L2 cache. The app also calls `osSetSpeedupEnable(true)` at
start-up. An Old 3DS or 2DS does not offer the New-model memory mode, so the
.cia does not start there. The .3dsx file runs in an emulator or from a
homebrew loader, and it gets the memory mode of that loader.

## Screenshots

Screens from the Azahar emulator, top screen only (400 x 240).

| | |
|---|---|
| ![The start page](docs/start-page.png) | ![A page with a picture and a coloured box](docs/pictures.png) |
| The start page. Press START to type an address or some search words. | A page with a picture and a CSS box. |
| ![A Wikipedia page](docs/wikipedia.png) | ![The settings page](docs/settings.png) |
| A Wikipedia page on the English site. Links are underlined. | Settings: start page, search engine and theme. |

The bottom screen is the button panel: BACK, NEXT and RELOAD, the address
box (ADDR), SEARCH, FIND, IMAGES, FEED, LITE, CLOUD, READER, SECTIONS,
SETTINGS, FILES, BOOK, SAVE, HIST and EXIT. The d-pad moves and the A and
B buttons pick and leave. See [Controls](#controls) for the full list.

## What it does

* Opens any http or https address. Plain http works even when the
  certificate file is missing; https needs it.
* Follows redirects and relative links.
* Follows refresh and simple script moves (`meta refresh`,
  `location.href` / `replace` and friends) when the page itself
  holds no links. Pages that need a full script engine still stop
  there.
* Draws pictures in the page, not just their names. A picture that the
  page declares as small (a `width` and a `height` of 32 pixels or less,
  as icons have) takes a small place in the text, and the words go on
  both sides of it. A page that gives only one side of a small picture
  gets a square place, because icons are square. A bigger picture keeps
  a line of its own, and the line is only as tall as the picture. A
  picture with no size keeps a line of 300 x 124 pixels. Up to 128
  pictures on a page become places; the rest stay as their text. The
  browser loads the pictures in view by itself, two at a time, about
  0.1 s apart, and keeps up to 48 of them in the texture cache. The
  Settings page has a Pictures section with a link that turns this
  automatic load off, or back on; the setting is kept in
  `settings.txt` as `autoimg=1` or `autoimg=0`, and IMAGES always
  works. A web picture is fitted into 256 x 256 pixels, a YouTube
  thumbnail into 128 x 128, and every texture is RGB565 (2 bytes a
  pixel), so a texture is 128 KiB or 32 KiB. When linear RAM falls
  below 4.25 MiB, the texture used longest ago goes back first.
  Touch IMAGES to load the rest of the page at once. Touch a picture
  link, or the picture name, to see the whole picture on the screen.
  Lazy pages that keep the address in `data-src` or `srcset` work the
  same way. A link that holds a picture stays one link: the words before
  the picture, the picture and the words after it all open the same
  address. The page cache and the viewer use one function, `pic_make`,
  so a picture is fetched, decoded and put on the GPU in one place. A
  picture that the page already loaded opens at once, with no second
  download. A big file gets a smaller box that keeps its shape, and a
  placeholder shows while the file loads. A picture that fails says
  "Picture did not load". When a page gives no size for a picture, the
  browser keeps the real size of the decoded file and reads the page
  again with the right box; the view stays on the same picture, so the
  reader does not jump.
* Draws the page with sizes, like a browser: a heading is larger than
  the text, `h1` is the largest. Lists are indented and get a bullet,
  quotes are indented, `<pre>` blocks keep their spaces and their line
  breaks, table rows become lines of cells, and `<hr>` is a rule.
* Draws real CSS boxes. A block element gets a box from its page styles:
  `div`, `section`, `header`, `nav`, `article`, `aside`, `blockquote`,
  `pre`, `table`, `tr` and a button-like link. Each box holds
  `background-color`, `color`, `border` (1 to 2 pixels, solid),
  `padding`, `margin`, `width`, `max-width` and `text-align` (left,
  centre, right). A box with a `width` or `max-width` moves its text to
  its own left edge, and the words wrap inside the box, so a wide page
  stays in the 400 x 240 screen. Boxes nest: a heading inside a card
  starts at the card's padding, and the card's colour covers it. The
  text takes the colour of the inner box, or a colour that reads well on
  the box background. A link with a `btn`, `button` or `badge` class
  draws as a small button, and a `pre` block gets dark shading and a
  border, so code reads apart from the text. A table row is one box, and
  its cells sit in the row line with a `|` between them, so columns stay
  apart. A page without such styles still gets these defaults: `pre`
  dark with a border, `blockquote` a 2 pixel border, a table row a thin
  border, and a button a blue box. A page gives up to 200 boxes, and a
  box holds up to 16 levels of nesting. Margins on the outside of a box
  are not drawn; the line grid keeps the blocks apart. Positions,
  `float`, `@media` blocks and child or descendant selectors do
  nothing.
* Runs the small scripts of a page. Before the page is read, each inline
  `<script>` block runs once in a small interpreter: numbers, strings,
  `if`, `for`, `while`, functions, `Math`, and a part of the `document`
  object: `document.write`, `getElementById`, `querySelector("#id")`,
  `el.style.display`, `el.hidden`, `innerHTML`, `textContent`,
  `document.title` and `location.href`. Text a script writes takes the
  place of the script, and a part a script hides does not show. A script
  that moves to another address opens it. Only a page up to 512 KB runs
  its scripts; one script may hold 12 KB of code and do 200,000 steps,
  and the page may grow to 3 MB. A script with `src=` does not run.
  Timers, events, network requests, frameworks and modules do nothing.
  The status bar says "Scripts ran on this page." when a page had
  scripts.
* Opens any http or https address.
* Follows links that jump inside a page (`#section`). The browser scrolls
  to the matching line and does not download the page again.
* Keeps cookies, so a site that needs a session works on the next page
  and after a restart. Each request reads the small file
  `sdmc:/3ds/browser3ds/cookies.txt` and writes it back in the Netscape
  cookie file format. Pages, pictures and the pages that hold video use
  that one file, so a page and its pictures keep the same session. A line
  holds the server, the path, the end time, the name and the value. A
  cookie that has ended is not sent.
* Reads a page that needs JavaScript through the cloud reader. Touch
  CLOUD and the browser asks a text reader for the page. The readers are
  tried in order: your own reader (`cloud=`), then `r.jina.ai`, then
  `r.smry.ai` (or the list in `readers=`). A reader that is rate limited
  (429), refuses the page, fails or times out hands the page to the next
  one at once, and the status line says which reader answered. A reader
  opens the page with a full browser and sends its text back as
  Markdown. The browser turns the headings, lists, links and pictures
  into its own blocks, so the page reads like the other pages. The
  address stays the address of the real page, so Back, Forward and
  RELOAD work as before. The CLOUD button says CLOUD ON while the text
  is shown, and a second touch goes back to the real page. When a page
  brings `<script>` tags but almost no text (12 lines or fewer, 4 links
  or fewer, and less than 120 letters of text), the status bar says
  "Page needs scripts. Touch CLOUD for its text." The answer is limited
  to 8 MB, and one request took 1.7 s and 2.9 s on the emulator. The
  address of the page goes to Jina, so do not use it for a private page.
  A site that blocks every reader gives a short message in the status
  bar, for example "The readers answered 403. Try again later.", and the
  page on screen stays. Free use of the services is rate limited, so a
  second try can take longer.
* Keeps reader text lean. In text mode the `![alt](picture)` tags of a
  Markdown answer are dropped (`mdimg=0`, the default): the words stay,
  the picture items and their downloads do not. The layout already keeps
  at most one blank line between blocks, so a reader answer full of empty
  lines makes no empty rows. The converter keeps its response and output
  buffers between answers, so a second CLOUD touch does not ask for the
  same memory again.
* Uses your own cloud reader when you have one. Put its base address in
  the settings file (`cloud=https://...`) and CLOUD asks it for
  `?url=<page>` instead of Jina. The answer is clean HTML with small
  JPEGs, so the console does less work and the page opens faster. The
  `proxy/` folder holds a ready reader for a Node host (Readability and
  small JPEGs) or a free Cloudflare Worker (menus and scripts removed,
  pictures unchanged). See "Your own cloud reader" below.
* Opens a heavy site on its light version. When lite sites are on (the
  default), reddit.com opens old.reddit.com, cnn.com opens lite.cnn.com,
  npr.org opens text.npr.org, facebook.com opens mbasic.facebook.com and
  68k.news opens FrogFind News. The light pages have no scripts and load
  fast. The address bar shows the page that opened. Touch LITE to open
  the other version of the page, and turn lite sites off in the settings
  page (`lite=0`).
* Shows RSS and Atom feeds as a page. A page that is a feed gets a title,
  one line per item, the date and the summary. A page with a feed link in
  its head gets the status "Feed found. Touch FEED." and FEED opens the
  feed. This works with Reddit `.rss` addresses, YouTube channel feeds
  (`youtube.com/feeds/videos.xml?channel_id=...`) and blogs. The browser
  reads up to 80 items and 4 MB of a feed, and runs no scripts.
* Searches with FrogFind too. The search engine list has FrogFind, a
  search made for old browsers, next to DuckDuckGo Lite, Bing and Google.
* Keeps only the main text of a page, like a reader mode. Touch READER
  and the browser looks for the part that holds the article: `<main>`,
  `<article>`, `role="main"`, or an element whose id or class names the
  text (`mw-content-text`, `post-content`, `article-body`, ...). It then
  reads that part only. In that read it also drops `<nav>`, `<aside>` and
  `<footer>` parts, and the parts with a `class` or `id` word such as
  `sidebar`, `menu`, `nav` or `footer`, or a `role` of `navigation`,
  `complementary` or `contentinfo`. Touch READER again for the whole page. The page is
  read again from the card, so the button needs no second download. When
  a page has no such part, the status bar says "Reader: no main part on
  this page." and the whole page stays. The button is on the bottom
  screen, next to IMAGES, and it says READER ON while it is on.
* Shows the sections of a page. Touch SECTIONS and the bottom screen
  lists the headings of the page, six rows at a time, in the order they
  appear. A heading inside an indent shows its level. The row of the part
  that is on the screen is marked. Touch a row to jump to that heading.
  L / R move the list by six rows, and B closes it.
* Manages the files on the card. Touch FILES or open `about:downloads`
  for the pictures, videos and sounds that the browser saved. Each file
  shows its size, a `delete` link, and pictures also have an `open` link
  that shows the file with no new download. A "Delete all downloads"
  link empties the folder. `about:saved` shows the size of each saved
  page next to its name.
* Lets you change how the browser works. Touch SETTINGS or open
  `about:settings` to set the start page to the last page you opened,
  choose a search engine (DuckDuckGo Lite, Bing, Google or FrogFind),
  change the theme (dark, light or amber), set 68k.news as the start
  page, turn lite sites on or off, and clear the cookies or the page
  cache with one touch. The browser reads
  `sdmc:/3ds/browser3ds/settings.txt` at start, so you can also edit it
  on a PC: `home=`, `search=0..3`, `theme=0..2`, `cloud=`, `readers=`,
  `mdimg=0..1`, `lite=0..1`, `autoimg=0..1`.
  The adblock mode stays in the same file.
* Shows what it uses. Open `about:memory` (the start page links to it) for
  the model and its memory mode, the heap used and free, the lines, links
  and pictures of the last page, the time that page took to read, the
  frame time and the limits of this build.
* Keeps a back and forward history. Back and Forward show the page again
  at the line where you left it, and RELOAD keeps that line too. A new
  page starts at the top.
* Shows the page text, wrapped to the 3DS screen.
* Reads UTF-8 pages and converts Latin-1 and Windows-1252 pages to UTF-8.
* Collects the links and lets you walk through them and open them.
* Lists `<video>` and `<audio>` files as `[video]` / `[audio]` links
  (`[media]` for a bare `<source>` or `<embed>`).
  Opening one saves it to `sdmc:/3ds/browser3ds/media/` (up to 200 MB).
  Typing the address of a media file saves it the same way.
* Plays the files that it saved. A `.mp4` file gets a `play` link: on the
  New 3DS the hardware H.264 decoder (`mvdstd`) starts, the picture fills
  the top screen, and the status line says what the sound track holds.
  A pauses, B stops, LEFT / RIGHT jump 10 seconds. A `.wav` file plays
  with sound: A pauses, B stops, LEFT / RIGHT jump 10 seconds, and
  UP / DOWN set the volume. The sound goes through `ndsp` from a ring of
  eight buffers (about 0.37 s) in linear RAM, and a worker thread reads
  the card, so the picture and the buttons never wait for the file. The
  worker sleeps on an event and wakes when the player frees a buffer, so it
  uses no time while the ring is full; a 200 ms timeout is the safety net.
  The player fills three buffers before it starts, so a slow card cannot
  cut the first moment, and it says "Buffering ..." if the ring runs dry
  later.
  A sleep pauses the DSP and a wake up starts it again, unless A paused it.
  The ring stays in linear RAM for the session (64 KiB), so a play does
  not hand eight blocks back and forth in the same heap as the picture
  textures; the app gives it back at exit. The worker thread runs on a
  16 KiB stack: its largest frame is a 4 KiB read buffer. The player frees
  the decoder and the sound system at stop and at the end of the file.
  Files that this browser can not decode stay in `media/` for another
  player.
* Has a YouTube mode. The start page links to it, and you can open
  `about:youtube`, `about:ytsearch`, `about:yt-subs` or
  `about:yt-history`. The bottom screen shows five tabs: BACK, HOME,
  SEARCH, SUBS and HIST. A video page holds the thumbnail, the title,
  the channel, the length, the views, the description and up to ten
  related videos, with the streams that the player can take. The browser
  builds these pages from a public JSON API (Piped or Invidious), so no
  YouTube page loads and no script runs. The lists sit on the card
  (`yt-subs.txt`, `yt-hist.txt`). A play link saves the stream to
  `media/video.mp4` and plays it; a save link keeps it as
  `media/video-<id>.mp4`. A pauses, B stops, LEFT / RIGHT jump 10
  seconds. The picture has no sound: a YouTube stream holds AAC or Opus
  audio, and this console has no decoder for those. The player says so
  on the screen. The quality cap and the API servers are on the settings page
  and in `settings.txt` (`ytq=`) and `ytapi.txt`.

* Blocks ad and tracker servers, like uBlock Origin Lite. Type
  `about:adblock` for the settings: Off, Basic, or Complete.
  Complete also cuts tracking tags (`utm_*`, `fbclid`, ...) from links.
* Saves bookmarks. Touch BOOK on a page, then open `about:bookmarks`
  to go back to it. Up to 200 entries in a small text file, so no
  extra memory is used. Each entry has a `del` link to drop that one page.
* Records visit history. Touch HIST or open `about:history`. Up to 200
  visits, newest first, in a small text file. Only pages that load are
  recorded: saved files, error pages and blocked pages leave no trace.
  A visit waits in a small RAM ring and goes to the card in one write
  after 3 quiet seconds (or when the history page opens, the console
  sleeps or the app ends), so a page that is left at once costs no card
  write, and a quick run of visits is one write, not one each. The
  settings file works the same way: a toggle marks it, and the file goes
  to the card 2 seconds after the last one.
  Both lists have a Clear link at the bottom.
* Keeps offline copies. Touch SAVE on a page, then open `about:saved`
  to read it with no network. Up to 50 copies (8 MB each) in
  `sdmc:/3ds/browser3ds/saved/`. Links inside a copy still need network.
* Finds words on the open page. Touch FIND, type the words, then touch
  FIND again for each next match.
* Collects GET search forms, so the site search works from the console.
* Has a search box. The words go to the search engine set in
  `about:settings`: DuckDuckGo Lite by default, or Bing or Google.
* Uses the search box of a page. Touch SEARCH, type the words, and the
  browser sends them to the page form. This works with GET forms, which
  most site search boxes use.
* Touch buttons on the bottom screen. A press lights the button at once
  and the action runs when the finger lifts, so a drag across a button
  does not start it. A drag on the bottom screen scrolls the page: at
  most three lines a frame, and a quick drag adds a flick of at most
  three lines a frame for six frames. Both limits keep a fast finger
  from jumping through a long page.
* Checks the TLS certificate of secure sites. It does not accept a broken
  certificate.

## What it cannot do

This part is important, so it is plain: **no browser that you write from
scratch on the 3DS can show every website.** The 3DS has a 268 MHz ARM11 CPU
and 128 MB of RAM. This browser therefore has hard limits:

* No full CSS. Simple boxes with a colour, a border, padding, a margin
  and a width are drawn, but there are no floats and no columns: the
  text keeps one column. A page that puts its layout in floats keeps
  its plain text order.
* No full JavaScript. Most pages depend on a script engine, and many
  run no text at all when the engine is missing. A page that needs
  `fetch`, events or a framework shows its plain text, or nothing.

* It runs only a small part of JavaScript (see above). Pages that build
  their text with a framework (YouTube, Gmail, X, most shops) show very
  little or nothing.
* Its CSS layout is small. It draws boxes, colours, borders, padding,
  widths and text alignment (see above), and the pictures of the page.
  It has no columns, no floating boxes, no gradients, no web fonts and
  no exact positions. A page looks like a clear text document with
  boxes and pictures, not like Chrome.
* The reader mode is a guess. The browser has no CSS and no script, so it
  looks at the tags and the names that most sites use for their text. On
  some pages it keeps a piece of a menu, and on other pages it drops a
  piece of the text. A page that holds many `<article>` elements, like a
  news list, keeps the whole page: no single part is the text there. A
  page that builds its text with script has nothing to find.
* No logins. It keeps cookies now (see above), but a login needs a
  password field and a form that uses POST, and this browser uses only
  GET forms with a text field. A site that logs in with JavaScript
  (Google, YouTube, Reddit, GitHub) also needs a script engine, which this
  browser does not have. A site that starts a session with a plain page
  keeps that session, and the cookie stays on the card for the next run.
* A page of up to 48 MB loads. The download stops at 48 MB and the page
  shows "Page too big" with the size in KB. The stop comes at once, so
  the browser does not fetch a whole 60 MB page first.
* A page keeps at most 750,000 lines, 20,000 links, 8,000 section
  targets and 128 picture places. A page that goes past one of these
  numbers shows "Page cut: the page is too big for this browser." The
  picture memory holds 48 pictures at a time (see the picture part), and
  the texture used longest ago goes back when linear RAM falls below
  4.25 MiB. The limits are in `source/html.h`, `source/net.h`, `source/img.h`
  and `source/main.c`.
* The biggest page needs about 60 MB of RAM for its text and its line,
  link and picture lists, so it fits the 124 MB mode of the .cia and is
  tight in the 96 MB mode of a loader. A page that does not fit shows
  "Not enough memory for this page. Close the page and try again." and
  the status line says the same, not an SD card error.
* The download of a page or a file stops as soon as every byte that the
  server announced is on the card, so an open TLS connection can not hold
  the console. A server that sends less than 1 KB/s for 20 s is stopped
  with the error message from the network layer. The browser also counts
  the bytes of every transfer: when no new byte arrives for 20 s, the
  transfer stops and the page says "The server stopped sending data. Try
  again." A page that did not arrive in full is deleted from the card.
* Video plays only as progressive H.264 in an MP4 file, and only on
  the New 3DS / New 2DS XL: the player calls `mvdstd`. An Old model gets
  "No video decoder", and the file stays in `media/`. A video frame is
  RGB565, so the colors are close but not exact. A frame that is more
  than 80 ms late is not drawn: the next one comes at once, so the
  picture catches up with the clock instead of falling further behind.
  After six skips in a row the player draws that picture anyway and
  moves its clock to it, so a decoder slower than the stream still
  shows a picture.
* A video has no sound in this browser. YouTube and most MP4 files hold
  AAC (some hold Opus), and the 3DS has no homebrew decoder for either.
  The player reads the sound track of the file and says what it found,
  for example "Sound: no. The track is AAC; this console has no AAC
  decoder." An MP4 with a PCM track says "Sound: no. The player keeps
  to the picture." Only WAV files play with sound.
* Sound plays for WAV files: PCM, 8 or 16 bit, mono or stereo, 4000 to
  48000 Hz (also WAVE_FORMAT_EXTENSIBLE with PCM inside). MP3, AAC,
  Opus and other compressed audio are not decoded. `ndsp` needs the DSP
  firmware on the card (`sdmc:/3ds/dspfirm.cdc`, made by Luma3DS); without
  it, the player says "No sound system" and keeps the file.
* Pages that build their player with JavaScript (YouTube, Twitch, most
  shops) show very little or nothing.
* Forms work only when they use GET (a plain address query) and hold a text
  field. Forms that use POST, forms with a password field, checkboxes and
  buttons are not used. The browser keeps one form per page. It prefers a
  field declared as `type="search"`, then a field named like a query
  (`q`, `search`), then the first form.
* Old TLS only. The 3DS TLS library speaks TLS 1.2 at best, so a site that
  accepts only TLS 1.3 does not answer.
* While a page downloads it goes to `sdmc:/3ds/browser3ds/page.html`, not
  to the memory. The app then reads that file in parts, and the plain text
  it makes goes to `sdmc:/3ds/browser3ds/plain.tmp` on the SD card. The
  lines are cut from that file through a 64 KB window, so the page text
  sits on the card and not in the RAM. A page is cut only at 750,000 lines
  or 20,000 links. A link with an address longer than 511 characters is
  shown as plain text, not as a link. When a page is cut, the status bar
  says "Page cut: the page is too big for this browser."
* The SD card must stay in the console. The page text and every saved
  page go there. If the card is gone or full, the status bar says "The
  page could not be read. Check the SD card." A failed, stalled or
  cancelled download leaves no part file behind, and the browser deletes
  a `plain.tmp` or `page.html` left by an earlier run when it starts.
* A `#section` link works only when the page marks the section with an
  `id` or a `name`. The browser keeps up to 4000 sections, with names up to
  95 characters. When a section link finds no target and the page was cut,
  the browser says so.
* It is slow on heavy pages (several seconds).

Text-first sites work well: Wikipedia (mobile), Hacker News, Gutenberg,
documentation sites, blogs, forums, government and news text pages.

## Your own cloud reader

The built-in cloud readers are `r.jina.ai` and `r.smry.ai`: shared
services, rate limited, and the page address goes to them. The browser
tries them in order, and the `readers=` line in the settings file takes
your own comma list of prefix readers instead (for example
`readers=https://r.jina.ai/,https://r.smry.ai/`). The `proxy/` folder
holds a small reader of your own. It fetches the page with modern TLS, finds the article with
Mozilla Readability, drops scripts and menus, and sends the pictures back
as JPEGs of at most 480 pixels wide (with `sharp`).

Run it on a PC:

```sh
cd proxy
npm install
npm start
```

Then add `cloud=http://<your-pc>:8080` to `sdmc:/3ds/browser3ds/settings.txt`
and touch CLOUD on a page. Your reader is asked first; when it fails,
hurts for a rate limit or sends no answer, the built-in readers take over.
For a test with a page on the same PC, start the proxy with
`ALLOW_PRIVATE=1 npm start`.

Deploy it free:

* Cloudflare Workers: `cd proxy && npx wrangler deploy` uses `worker.js`.
  No npm packages, no Readability and no `sharp`: HTMLRewriter strips the
  page and pictures keep their size. 100,000 requests a day on the free
  plan.
* Render, Koyeb or Fly.io: use `proxy/` as the service, build command
  `npm install`, start command `npm start`. The free tiers sleep when no
  one uses them, so the first request can take longer.

The proxy answers `/?url=` with the article, `/img.jpg?u=` with a picture,
and `/health` with `ok`. It reads only `http` and `https`, never a private
address, and stops at 3 MB for a page and 4 MB for a picture. It runs no
scripts, so a page that builds its text with scripts comes back thin.
`proxy/README.md` has the details.

## Lite sites and feeds

The modern web is heavy for the 3DS. Two small parts of the browser cut
it down:

* **Lite sites.** When `lite=1` (the default), the browser opens the
  light version of a heavy site:

  | Address you open | Address the browser uses |
  | --- | --- |
  | reddit.com, www.reddit.com | old.reddit.com |
  | cnn.com, www.cnn.com, edition.cnn.com | lite.cnn.com |
  | npr.org, www.npr.org | text.npr.org (the story number) |
  | facebook.com, m.facebook.com | mbasic.facebook.com |
  | 68k.news | frogfind.com/news |

  The path stays the same, so an article link still works. The LITE
  button opens the other version of the page. 68k.news sends a redirect
  that the 3DS downloader follows with no body, so the browser goes
  straight to FrogFind News. Set `lite=0` in the settings file, or use
  the settings page, to turn the rewrite off. FrogFind is a search
  engine, not a proxy: it finds pages for old browsers but can not open
  any address for the browser, so it is the search option here. The
  browser has its own YouTube player, so YouTube links do not need an
  Invidious or Piped site.

* **Feeds.** A page that is an RSS or Atom feed becomes a normal page:
  the feed title, "N items", and for each item the title (a link), the
  date and the summary. The browser finds a feed link in the head of a
  page (`<link rel="alternate" type="application/rss+xml" href="...">`)
  and says "Feed found. Touch FEED." FEED opens it. Reddit `.rss`
  addresses, YouTube channel feeds and blogs all work this way.

FrogFind is also a search engine in the settings page, and the settings
page has a link to make 68k.news the start page.

## YouTube mode

The browser has a small YouTube client of its own. It never loads a
YouTube page: a public JSON API does the work, and the browser builds
the page from the answer.

* The bottom screen shows five tabs in place of BACK / NEXT / RELOAD /
  TOP: BACK, HOME, SEARCH, SUBS and HIST. Touch a tab. LEFT / RIGHT
  still move between the links of the page, and B goes back.
* HOME lists Search, Subscriptions, History and a test video.
* SEARCH asks for words, then lists the results with their length and
  channel.
* A video page holds the thumbnail (touch its link to see the picture),
  the title, the channel, the length, the views, an About part with the
  description, and up to ten related videos. Touch Subscribe to keep a
  channel in `yt-subs.txt`; SUBS lists these channels, and a touch opens
  that channel's videos.
* HISTORY keeps the last 40 opened videos in `yt-hist.txt`, newest
  first. Both lists have a Clear link.
* The last two video pages, the last search answer and the last channel
  page stay in RAM for 30 minutes, so Back, Forward or a second visit
  needs no network. The tabs (HOME, SUBS, HIST) build their pages from
  the local lists, so a tab switch is instant. A new quality setting, a
  new API server list or Clear the cache drops the cached pages at once.
  All of them cost about 84 KiB of static RAM and no heap.
* The stream list holds what the built-in player can play: one H.264
  MP4 file with the sound track inside. YouTube sends that as one file
  at 360p today (format 18). A play link saves the file to
  `media/video.mp4` and starts the player; a save link keeps it as
  `media/video-<id>.mp4`. When an API offers an M4A track, a link saves
  it as `media/sound-<id>.m4a`. The player has no AAC decoder, so that
  sound plays in another player.
* A stream that fails or stalls gives way to the next one. The player
  tries the picked stream first, then the others from small to large. A
  download that fails or stops, or a decoder that shows no picture (or
  none for eight seconds), marks that host for a minute and moves on.
  When no picture plays, the browser saves the sound track instead, so a
  video that the decoder refuses still leaves a file to play elsewhere.
  B during a download stops the whole fallback with "Stopped." and does
  not mark the host.
* The settings page holds the quality cap (480p, 360p or 240p, 360p by
  default; `ytq=0..2`) and the list of API servers.

### The API servers

The browser has three built-in Piped/Invidious servers and tries each
one in turn. A file on the card replaces them:
`sdmc:/3ds/browser3ds/ytapi.txt`, one server on a line:

```
piped https://api.example.com
invidious https://yt.example.com
```

The first line is tried first, and a server that fails is skipped. "Use
the built in servers" on the settings page deletes the file.

### Limits of YouTube mode

* The picture is H.264 only, 360p at most, and with no sound.
* YouTube sends 480p, 240p and 144p as DASH pieces (video only). The
  player reads one complete progressive MP4 file only, so the stream
  list no longer offers them. A DASH file that you open from the media
  page says "No video track".
* The public servers refuse some videos with "Sign in to confirm you're
  not a bot". The page then says "No playable stream was found".
* The tabs, the lists and the pages work without these servers. Only
  the search and the stream list need one.

## Build

1. Install devkitPro for your system (https://devkitpro.org/wiki/Getting_Started).
   You need devkitARM and libctru.
2. Install the extra libraries and this project's dependencies:

   ```
   pacman -S 3ds-dev 3ds-curl 3ds-mbedtls
   ```

3. Build, in the project folder:

   * Windows: double-click `build.cmd`, or type `.\build.cmd` in a
     terminal in this folder. The window waits for a key when you
     double-click it.
   * devkitPro MSYS2 shell: run `bash build.sh`.

   Both scripts set up the paths and run `make`. You get
   `browser3ds.3dsx` in the same folder. You also get `browser3ds.cia`
   when `makerom` is on the PATH (see below). The build removes its
   linker and icon files when it is done, so the folder holds only the
   two files that a user needs.

The compiler flags are set by the Makefile: `-march=armv6k
-mtune=mpcore -mfpu=vfp -mfloat-abi=hard -mtp=soft -O3
-ffunction-sections -fdata-sections`, and the linker drops the unused
sections with `-Wl,--gc-sections`. The section flags let the linker
throw away every function that nothing calls.

Link time optimisation (`-flto`) was tried and taken out again: the
build had no warning, but two of two runs in Azahar stopped with an
undefined instruction on a Wikipedia picture load, with the program
counter at zero. The build without `-flto` ran the same load, the same
pictures and the same exit without an exception. The build of 11
December 2026 gives a 1,403,172 byte `.3dsx` and a 1,109,440 byte `.cia`
with a 1,079,808 byte content file, with no compiler warning.

### The .cia file

`browser3ds.cia` starts from the Home Menu like a game. It shows a banner
with the Browser 3DS art while the tile is picked. It needs
[makerom](https://github.com/3DSGuy/Project_CTR/releases): download the
`makerom` zip for your system, and put `makerom` (or `makerom.exe`) in the
same `tools/bin` folder as `3dsxtool`. If `make` cannot find makerom, it
skips the .cia and still builds the .3dsx.

The .cia asks for the New-model memory mode as well as the 804 MHz clock
and the L2 cache, in its file header and at runtime. An Old 3DS or 2DS
does not offer that mode, so the .cia is for the New 3DS and the New 2DS
XL only. The .3dsx gets the clock and the memory mode of its loader, so
on an Old model it runs at 268 MHz with 64 MB, and a very big page can
then run out of memory.
The banner art in `resources/banner.png` (with the silent tune in
`resources/banner.wav`) is packed into the .cia with
[bannertool](https://github.com/diasurgical/bannertool/releases): put
`bannertool.exe` next to `makerom`. Without it the .cia still builds, but
with no banner.
The .cia changes how the app starts and what it can reach:

* A tile on the Home Menu, with the icon and the banner art (a still
  image, no animation).
* Full SD card access, given by the app permissions in
  `resources/cia.rsf`.
* Sleep mode and the usual app behaviour (Home button, close, and
  so on), the same as a game. An APT hook runs at sleep, wake up and
  exit: a download is cancelled before the socket dies, the next request
  opens a fresh connection, the DSP pauses and resumes with the console,
  and an exit stops the sound and the worker.

The .cia is not signed by Nintendo, so the console needs a signature
patch to install it. Luma3DS does this; most homebrew setups already
have it.

The title ID is `000400000FF3D500`. Type `make cia` to build only the .cia.

`build.cmd` uses `%DEVKITPRO%\msys2` when `DEVKITPRO` is set. Else it looks
for a portable MSYS2 in `%LOCALAPPDATA%\Freebuff\3ds-sdk\msys64` (the one this
project was built with), then for `C:\devkitPro\msys2`. If it finds none, it
prints the command to use in the devkitPro shell.

The project folder must have no spaces in its path. The toolchain fails on
such a path.

If you get "Please set DEVKITARM in your environment", use one of the two
scripts. They export `DEVKITPRO` and `DEVKITARM` for you.

HTTPS gets its random data from the console's `ssl:C` service. `net_init()`
opens it with `sslcInit(0)`. If you remove that call, HTTPS pages still load,
but the secure connection uses weak random data.

## Install on the console

### With FBI and a QR code

1. In FBI pick **Remote Install**, then **Scan QR Code**, and scan this
   code. FBI downloads the newest .cia and installs it.

   ![FBI QR code](docs/fbi-qr.png)

2. Copy the certificate bundle as in step 2 of the next section. Without
   it every HTTPS site fails with a certificate error.

To make a new release: commit the work, tag it (`git tag vX.Y.Z`), push
the tag, attach the fresh `browser3ds.cia` with
`gh release create` (bannertool must be installed so the .cia has its
banner), and check that the QR code still scans (it points at
the newest release, so it needs no change).

### The .cia file (recommended)

1. Copy `browser3ds.cia` to the SD card, for example to `/3ds/`.
2. Make the folder `sd:/config/ssl/` and copy `data/cacert.pem` into it as
   `sd:/config/ssl/cacert.pem` (see below).
3. Start FBI (or another title installer) and install `browser3ds.cia`.
4. Open **Browser 3DS** from the Home Menu.

The console needs a signature patch for this, because the file is not
signed by Nintendo. Luma3DS gives it.

### The .3dsx file

1. Copy `browser3ds.3dsx` to the folder `/3ds/` on the SD card.
2. Make the folder `sd:/config/ssl/` and copy `data/cacert.pem` into it as
   `sd:/config/ssl/cacert.pem`.

   The certificate bundle is required. Without it every HTTPS site fails with
   a certificate error. The bundle in `data/` comes from curl.se and holds the
   public root certificates.

3. Start the Homebrew Launcher and pick **Browser 3DS**.

## Speed

The app keeps one network handle for every request. Its connection, its
TLS session and its cookies stay alive between pages, so a second page on
the same server skips the handshake. The cookie list is read once at the
start and written once at exit, not on every request. The socket stack
takes 1 MiB at startup and libcurl reads an answer in 128 KB blocks (64
KB before). The download time on the test link did not move in a way
that a single run could show. A transfer runs on the worker thread, so
the frame loop keeps going; B stops it.

A page keeps its layout while its bytes do not change. RELOAD of such a
page fetches the body, compares a hash, and says "Page unchanged." without
reading or laying out the 1.5 MB file again. The adblock mode is part of
the check, so changing it reads the page again.

Each frame draws only the link underlines of the screen. Two binary
searches cut the link list to a small window, which matters on a page
with two thousand links.

The HTML reader copies a plain run of text in one call, not one byte at a
time, and the search for a raw tag end (`</script`, `-->`) jumps with
`memchr` to the next `<` or `-` instead of comparing at every byte. The
JSON reader copies a string span with no escape in one `memcpy`, and it
reads each stream or search object in place, so a 100 KB API answer costs
one pass and no 8 KiB copy per item.

Every count and length from a page or an API is clamped before it is used.
A page keeps at most 8192 different addresses, the style table stops at
the line cap, and a number from a JSON answer is held to its range (a
length of 999999999999 seconds becomes one day, not a wrapped int). A meta
refresh with a delay over 5 seconds is not followed: a page can not send
the reader on at once with a fake long wait.

A stream or API host that failed or stalled is skipped for 30 seconds,
so the next request does not wait on the same dead mirror. Each failure
in a row doubles the hold (30 s, 60, 120, 240, then 300 s), and a host
that answers again is trusted at once. Only a request with no answer or a
server error (5xx) marks a host: a 4xx answer proves the host works, so a
wrong address or a missing video does not hide a good server. The table
holds six hosts and costs a few hundred bytes.

A media download that stops keeps its bytes. The next try asks for the
rest with a range request, up to three tries, and the file is put together
only when every byte is in. A server that ignores the range and sends the
whole body again starts the file over once, so a half copy can never pass
for a complete one. The range is sent on every request, 0 included: the
connection is shared, so a page after a resumed download keeps its head.
A request that a new view has replaced stops at once: a page load cancels
when the reader goes Back, opens a link, reloads, presses START or taps a
button or a YouTube tab, and a picture download gives way to a tap on a
button or a tab. A page may send at most 5 redirects; a longer chain
ends with "Too many redirects. The page sends the reader in a circle."
An address over 2000 characters is refused before a request starts, and
the address box takes at most 500. A page that never answered gets one
more line in the error page: "The console may be offline. Check Wi-Fi,
then touch RELOAD." The request log is off by default; the settings page
has a Diagnostics switch (`debug=1` in `settings.txt`) that writes one
line per request to `sdmc:/3ds/browser3ds/net.log` (address, status,
size, time, error). With the switch off, no line is made and no card
write happens.

Pictures fit into 400 x 240 pixels, the screen size. A source above 8
megapixels or a side above 8192 pixels is refused from its header, before
the decode. All pictures share one buffer for the fitted result, so a
page with many pictures stops fragmenting the heap; the buffer goes when
the page changes and at exit.

The GPU puts a picture in the tiled order of a texture with one
`GX_DisplayTransfer`, not with a CPU loop. The CPU copies the rows of the
picture into one staging block of 256 KiB, made once at 32-byte
alignment, and the DMA engine writes the tiles. Every picture slot keeps
one texture of 256 x 256 pixels for the whole session, so the linear
heap grows by 128 KiB for each slot that shows a picture and then keeps
that size, and the full screen viewer owns one more such texture, so a
long browsing session gives linear RAM no holes. The memory page shows
the free linear RAM and both numbers, for example 28073 KiB free with
2048 KiB in textures and 256 KiB in the staging block.

The picture pool has a three step ladder. *Normal* is the state of a
heavy page: linear RAM above 4.25 MiB and the heap above 192 KiB free.
*Tight* starts below either line: no picture starts by itself any more
(the automatic load stops; IMAGES still loads them one by one) and no
new fitted picture goes to the card cache. *Critical* is below 262 KiB
of linear RAM or 96 KiB of heap: the next texture only comes after the
texture used longest ago goes back to linear RAM. The memory page says
which step is on, and a tight step that stops the automatic pictures
says "Memory is tight. Pictures wait; touch IMAGES." once in the status
line, so a grey box does not look like a fault.

One picture address has one slot. A thumbnail that appears twice on a
page, or a second request while the first is still loading, finds the
same slot; after a slot is made, the fitted picture on the card serves
the next visit, so no address is fetched twice. The one CURL handle
keeps its TCP and TLS connections warm between requests. A media
download goes to the card in 128 KiB pieces under a hard size cap and
never sits in RAM.

Automatic pictures wait while the page moves. A held key, a flick that is
still running and a slow frame all stop the next picture; six frames
after the input settles, one or two pictures in view load. A drag still
scrolls while a picture loads. A tap that starts during a load is dropped,
so the picture never starts another page by accident.

The draw loop uses only the layout that the HTML pass already made:
line wraps, line tops and heights are arrays. A line that ended above
the screen is skipped at once, a picture line is never skipped, and the
boxes and link underlines are already cut to the visible window. The
footer strings are parsed once (see above), so a still page changes no
text buffer and no layout state.

Measured in Azahar 2127.1 on 11 December 2026
(en.wikipedia.org/wiki/Nintendo_3DS, 509 lines, 136 links, 4 pictures):

| What | Before | After |
| --- | --- | --- |
| First load, A to the drawn page | 4.2 s (download 2.6 s, read and layout 1.2 s) | 4.2 to 4.9 s (network) |
| Reload of the same page | 4.2 s, full read and layout | 1.7 s, layout kept |
| Download on a second visit | 2.6 s | 0.6 to 1.4 s |
| Link underline loop for a frame | 136 links | about 10 links |
| Draw time for a frame of that page | 5.1 ms | 3.4 ms (3.1 to 3.4 in later runs) |
| Back to a cached page | about 1 s | about 0.3 s, no network |
| Heap used over 6 page switches | - | about 2.5 MiB, same after each |

A frame takes about 3 ms to build against 16.6 ms of screen time, so
scrolling holds 60 frames a second. The link loop alone changed nothing
in the draw time, because the other underlines were already skipped one
by one; it saves the walk on a very long page.

Measured again on 11 December 2026 with the smaller records and the
buffered input and output, on the same page:

| What | Number |
| --- | --- |
| Download of the page | 3221 ms from the network; a cache hit reports 0 ms with "From cache." |
| Read and layout | 1186 ms (3 MB page, 509 lines) |
| Draw time for a frame | 2.9 ms average, 3.9 ms slowest, over 1288 frames |
| Frame time | 16.1 ms average, 62 frames a second |
| Heap | 2793 KiB used (the arena grows as the page needs it) |
| Linear RAM | 29.4 MiB free; 128 KiB in picture textures, 128 KiB staging |

A link record is 4 bytes smaller (`startX` and `endX` are 16 bit, and
the `media` flag one byte), and the picture index of a line is 16 bit, not
32. That saves 80 KiB at the 20,000 link limit and 1.5 MB at the
750,000 line limit. The page body is written through a 64 KB buffer, and
the cache and saved-page copies move 64 KB a read, so a copy or a
download makes fewer SD card calls than the 16 KB blocks of the last
build.

The parser gives each common tag a small number. The block, box and
skip tests now use one hash of the name and a jump table instead of the
long `strcmp` lists they ran for every tag. The main dispatch still
compares names. Script, style, template and SVG bodies cost one search
to their end tag and nothing more. The footer title and the page
percentage are parsed once and kept in their own `C2D_TextBuf`; they are
made again only when the page or the scroll changes them.

A request now has its own patience. A page gets 20 s without a new byte,
a picture or a media file 12 s, and an API answer 8 s with a 4 s
connect limit, so a dead Invidious or Piped server gives way to the next
one quickly. A cancelled or failed transfer removes its half file at
once.

The FrogFind start page shows its logo through the GPU copy.
`about:memory` shows the download and layout times of the last page, its
draw cost per frame, the heap and the linear RAM.

## Threads and the text cache

The New 3DS has a third core that an app may use. At startup the app calls
APT_SetAppCpuTimeLimit(80) and starts one worker thread on core 1. Page
bodies, picture downloads and their decoding, and the API answers of
YouTube mode are downloaded on that thread. The small JSON parse then
runs on the main thread. The frame loop stays on core 0, so the top screen
keeps drawing during a download or a big JPEG, and scrolling still works
while a picture loads.

The CPU share follows the load. A job lifts it to 80 percent before the
worker wakes; after ten seconds without a job it drops to 30 percent, and
the system has the time back while the reader only shows a page.

One transfer handle keeps its sockets and TLS sessions between requests,
so a second page on the same server starts without a new handshake. A
request that failed or stalled drops that handle's connections: the next
request opens a new socket and a new TLS session. A sleep does the same,
so a wake up never reuses a socket that died with the radio. Every
call is checked. The app asks only on a New 3DS (`APT_CheckNew3DS`); an
older model keeps its one core. A refused 30 percent is not asked for
again, and a refused burst stays in place until the next job tries it once
more. The memory page shows the share and the core of the worker.

The worker is created on core 1 and then asks the system for an affinity
mask, so the frame loop stays on core 0 and a long decode cannot push a
frame aside. Some system versions ignore that call; the memory page says
whether the mask was taken, and the priorities then carry the order alone.
They run in one order: frame loop first (0x21 from the .cia header, 0x30
under the Homebrew Launcher), sound 0x34, worker 0x3C. An older model
keeps one core.

One job runs at a time, and a lock guards only the job state; a download
or a decode never runs under the lock. The worker sleeps on an event
between jobs, not in a poll loop. B stops the job, and a key pressed
during a picture load runs as soon as the picture is done. The network
handle belongs to the worker during a job. The worker keeps a 64 KiB
stack, because libcurl and its TLS library are deep call chains. The
audio worker uses 16 KiB: its largest frame is the 4 KiB card read buffer.
Both sizes were tried in the emulator and both keep a margin.

Text is parsed once. The lines of the open page are kept in a text
buffer and only the lines that scroll into view are parsed again. The
button labels are parsed once for the whole run. A frame of the
Wikipedia article now costs 3.4 ms instead of 5.1 ms, and a frame of the
FrogFind start page 2.9 ms instead of 3.8 ms.

The parsers hold their data in flat arrays. The HTML reader keeps every
line of text in one block and points into it, and the links, styles and
picture boxes are parallel arrays, so a page makes a few large
allocations, not one per tag. The CSS and JSON readers scan the buffer in
place and keep slices of it. The script reader grows its statement and
expression lists by doubling, so a block of 200 statements asks the heap
for about 5 blocks, not 200.

### RAM use of a page

A link used to carry its address in 512 fixed bytes. The old table grew
to 1024 slots for a page with 779 links, 536 KiB of address space, mostly
empty, and even a small page paid 134 KiB for the first 256 slots. The
addresses (links and picture sources) are now kept once per page in a
small hash pool, a link entry is 28 bytes, and a picture entry is 108
bytes. The app's heap after opening the same Wikipedia article (509
lines, 136 links, 4 pictures) read 2992 KiB used before this pass and
2793 KiB after it; a link-heavy or picture-heavy page saves much more. The picture table starts at 8 entries and grows by
doubling, not at 128 entries of about 620 bytes each.

The history stack holds up to 32 pointers and an exact copy of each
address, a few KiB in all. The page text itself sits on the card, not in
RAM, so there is no large inactive page to compress, and a deflate header
costs more than a 60-byte address saves. The app therefore interns the
addresses instead of compressing the history, and the memory page shows
the numbers, with the highest heap seen between frames and after a page
layout next to them.

A decoded picture stays in its slot when the page changes. A logo that
every page shows, or a thumbnail that Back brings back, is drawn from the
same texture, so the browser asks the host once and decodes once. Two
`<img>` tags with the same address share the slot too: in a test page
with the picture twice, and a second page with the same picture, the
host saw one request for `pic.png` and the memory page said one slot in
use. A slot goes back only when linear RAM runs below 4.25 MiB, oldest
first, and a slot that is on the screen is left for last.

A very long page grows its line arrays in 8192-line steps after 32768
lines, and each array grows with `realloc` on its own, so the peak does
not hold a second copy of six arrays. A single very long line of text
grows in 1 MB steps after 1 MB. The raw JSON of a YouTube page, which
can be a few hundred KiB, is cleared as soon as the page is built; the
raw HTML of a web page is never in RAM, because the reader streams it
from the card.

## Frames and the idle screen

The outline on the bottom screen is a modal overlay: only its own keys
act (up/down move the pick, L/R page, A jumps to the heading, B closes),
so a press never opens, reloads or scrolls the page behind it. A touch on
a row jumps too. Back and Forward put the link pick back where it was,
as well as the line.

The MP4 reader keeps 256 KB of read-ahead and skips the seek when the next
sample sits right after the one just read, so the next frames are already
in RAM when they are due. A read that comes back short asks again until
the unit is whole or the file ends, so a card that hands over less than
asked does not look like a broken video. The player draws its bottom bar
four times a second, not every frame, and a pause draws it once: the
picture keeps the frames. The sound screen does the same: a pause draws
once and waits for a key that changes something.

The 3D slider is off: the browser draws one picture for both eyes, so the
GPU makes no second view. When nothing on the two screens changes and no
key is touched, the frame loop sleeps instead of drawing the same picture
again. The pictures in view keep loading on those idle frames, and a
picture that arrives wakes the draw. A page that shows live numbers
(Memory and speed) still draws every frame. A frame after an idle gap is
not counted in the frame rate, so the rate stays the rate of real draws.
On the New 3DS the frame loop kept 60 frames a second on the test pages,
with a draw of about 3 ms.

## The cache on the card

Small pages and fitted pictures are copied to
`sdmc:/3ds/browser3ds/cache/`. The folder holds up to 24 MB and drops the
entry used longest ago. The cap is strict: the last entry goes too when it
alone would cross it, and an entry bigger than the cap is refused. The
index holds at most 192 entries. A page body is kept when it is 1 MB or
smaller. A page that was on the card for less than 15 minutes opens from
the cache and says "From cache."; Back and Forward accept a copy up to 7
days old. The page comes back in about 0.3 s and the memory page shows
"Download: 0 ms". Pictures come from the cache on a second visit, without
a download or a decode. The settings page shows the size of the cache and
has a button to empty it.

The index and every entry go to a temp file first and are then renamed
into place, so a run that is cut or a card that fills up leaves the old
file, never half a file. A temp file that a cut run left behind is
removed at the next start. The folders `media`, `cache`, `saved` and the
base folder are made once at startup, not at the first write. Settings,
history, bookmarks and the YouTube lists use the same pattern; when a cut
run leaves only the temp copy, the next start puts it back.

## Tested in an emulator

The app builds with devkitARM 16.1.0 from devkitPro, and it runs in Azahar
2127.1. Azahar is the emulator that continues Citra, which is no longer
maintained.

To repeat the test:

1. Start Azahar with the .3dsx file: `azahar browser3ds.3dsx`
2. The emulator SD card is the folder `user/sdmc/` next to `azahar.exe`.
   Put the certificate bundle in `user/sdmc/config/ssl/cacert.pem`.
3. Azahar has no system font file, so it uses its own replacement font.
   Text shows, but digits and the hyphen look loose.

Checked on 11 December 2026 in the Azahar emulator:

* `azahar -i browser3ds.cia` prints `Installed CIA successfully.` It
  writes the title to the emulated SD card, in the folder
  `title/00040000/0ff3d500`, with a content file of 1,079,808 bytes. The
  whole .cia file is 1,109,440 bytes.
* `ctrtool` reads the .cia as title `000400000FF3D500`, app memory 64 MB,
  CPU speed 804 MHz for a New 3DS, and the L2 cache on.
* Azahar only takes a .cia with `-i` (install). It does not start one.
  The .cia itself has not been run in the emulator. The same code ran
  from the .3dsx, and the .cia holds it in the same form.
* In an earlier run the address keyboard with its Open and Cancel
  buttons, the touch buttons, the page search box, a `#section` jump and
  back and forward all worked. The run of 11 December could not open the
  keyboard; see the note at the end of this list.
* The software keyboard is a system applet. Before it opens, a running
  job is stopped and let go (up to 1 s of wait), and the sound is
  paused. The sound starts again when the keyboard closes; the job does
  not. An OK with no words gives
  "Type an address or search words.", "Type search words." or "Type
  words to search on YouTube." at once, so an empty search never sends
  a request.
* A 3.2 MB Wikipedia page (United States) gives 9224 lines and 4000
  links, with no cut. The file on the card is 3,269,965 bytes.
* A test page with `<style>` rules and a `style=""` attribute keeps its
  hidden parts out of the text (`display: none`, `visibility: hidden`),
  draws `LOUDTEXT` bold, `HUGETEXT` larger and `PLAINTEXT` as usual. The
  same page on the host gives 8 lines instead of 12, and bold and big
  land on the right lines.
* A test page with scripts shows `WROTE TEXT` (from `document.write`),
  `5 HELLO` (a function and `toUpperCase`), `01234` (a `for` loop), `3b`
  (a split string), the title `New Title` from `document.title`, and no
  `BUY NOW` part (a script set `display: none`). The status bar says
  "Scripts ran on this page." A script that runs too long stops after
  200,000 steps, and a script that sets `location.href` moves to the new
  page. All of this was checked on the host, and the two pages were also
  opened from the emulator SD card in Azahar.
* The mobile Wikipedia main page (241 KB) runs its 4 small scripts in
  0.001 s on a PC and keeps the same 1291 lines, so the scripts change
  nothing there. The page still shows the JSON text of some `data-mw`
  attributes: the HTML parser does that on its own, with no rule and no
  script in play.
* Bold is drawn twice, the second time 0.7 pixels to the right. At the
  1x screen that reads as a heavier line, as the test page showed.
* SECTIONS lists the headings of a long test page in order, six rows at a
  time, with the part on the screen marked. A touch on the fourth row
  jumped the page to that heading, L / R moved the list, and B closed it.
* `about:settings` changed the start page to the open page, switched the
  search engine to Bing (`search=1`), changed the theme to light
  (`theme=1`), and cleared the cookies and the page cache; the files left
  the card and the other line (`adblock=0`) stayed. A new start opened the
  chosen start page with the light theme, with no input.
* `about:downloads` listed the pictures in the media folder with their
  sizes, opened one from the card with no download, and its `delete` link
  removed that file from the SD card. `about:saved` showed the saved page
  with `(1 KiB)` next to its name.
* Reader mode on a test article kept its headings, its bordered box and
  its inline picture, and left the page menu and the footer out.
* The section list keeps a `<br>` headline whole ("Line one line two"),
  cuts a long UTF-8 heading on a character, and skips a heading that holds
  only a picture. This was checked on the host.
* The reader proxy in `proxy/` answers a test page with clean HTML: no
  script text, no menu, no footer, absolute links, and the picture pointed
  at `/img.jpg`. The picture route turned a 47 KB PNG into a 3.1 KB JPEG of
  480 x 360. A page that is not a picture gave 415, `ftp:` gave 403, and a
  missing page gave 404. A page behind a redirect kept its relative picture
  and link in the new folder, and an `iso-8859-1` page came back as UTF-8
  with "Café" whole. This was checked on the host with Node 26.
* With `cloud=http://127.0.0.1:8095` in the settings file, CLOUD on the
  same test page asked the local proxy. The page came back without its
  menu, its script text and its footer, and its picture loaded through the
  proxy. The settings page showed the reader in use.
* RSS and Atom feeds were checked on the host and in the emulator. A
  3-item RSS feed made a page with the title, "3 items", the item links,
  dates and summaries (CDATA, tags and entities handled). An Atom feed
  did the same with `href` links and updated dates. A page with a
  relative feed link showed "Feed found. Touch FEED.", and FEED opened
  the feed page.
* The lite addresses were checked on the host: reddit.com to
  old.reddit.com, cnn.com to lite.cnn.com, npr.org to text.npr.org with
  the story number, facebook.com to mbasic.facebook.com, and 68k.news to
  frogfind.com/news. LITE on a page with no light version says "No lite
  version for this site." 68k.news and FrogFind were also checked with
  curl and the browser's user agent: both answer with their pages.
* 68k.news opens FrogNews in the emulator (544 lines, 149 links). The
  settings page showed "Lite sites: on", the FrogFind search option and
  the 68k.news start page link, and the toggle wrote `lite=0` and
  `lite=1` to the settings file.

### New 3DS build and its limits

`ctrtool -i browser3ds.cia` reads the header of the built file:

```
System mode:            prod (AppMemory: 64MB)
System mode (New3DS):   snake prod (AppMemory: 124MB)
CPU Speed (New3DS):     804MHz
Enable L2 Cache:        YES
```

The first line is the Old-model fallback that the header must carry. The
second line is the New 3DS mode: 124 MB of app memory, with the New3DS
bit. The app also calls `osSetSpeedupEnable(true)` after `gfxInitDefault()`.

Azahar answers the CPU share calls, but its affinity call is a stub, and
it runs the threads on the host CPU, so the emulator cannot show what the
second core or the 30 percent share does to a frame time. Those effects
are checked on real hardware only. The calls and their return codes were
checked in the emulator: the memory page showed 80 percent right after a
job, 30 percent after ten quiet seconds, and `Core pin: not taken` for the
mask.

`about:memory` in Azahar with the .3dsx file and a New 3DS profile, on
the Wikipedia article with its pictures loaded:

* `Console: New 3DS or New 2DS XL. Memory mode: 96 MiB.` The .3dsx gets
  the memory mode of the homebrew loader. The .cia asks for 124 MB.
* `Heap: 2793 KiB used, 490 KiB free, 3284 KiB in all. Peak seen:
  2819 KiB (frames and page layout).` This is the reading on the
  Wikipedia page with its pictures. The free and the arena numbers
  change with the run; the used part is the steady one. The peak is a
  little above the steady value, because the reader allocates the line
  arrays before the page shows. The heap grows as the
  page needs it, and it does not take the whole 124 MB up front. The
  link, picture and section lists also start small and grow, so a short
  page does not pay for 20,000 links or 128 pictures.
* `Linear RAM: 29.1 MiB free; picture textures 384 KiB, staging 128
  KiB.`
* `Frame: 17.0 ms last, 16.1 ms on average (62 frames a second).`
* `Limits: 750000 lines, 20000 links, 128 pictures on a page, 48 MiB a
  page.`
* `about:settings` showed a Pictures section. The link turned the
  automatic load to off, `settings.txt` got `autoimg=0`, and the
  Wikipedia banner stayed an empty place with the word "image" in it for
  16 s. IMAGES then loaded the banner. The page stayed where it was
  after the toggle, and one more load of the app read the file and kept
  the setting. With the setting off, a picture in view put `Pictures
  off. Touch IMAGES.` in the bottom bar, and `about:settings` showed
  `Automatic pictures: off. Turn them on`. With it on again, the
  Wikipedia banner loaded by itself after the next load.
* The Wikipedia article showed its donation picture by itself, about 4 s
  after it scrolled into view, with `Picture loaded.` in the status line
  and no IMAGES press. After IMAGES, `about:memory` showed `Linear RAM:
  29.1 MiB free; picture textures 384 KiB, staging 128 KiB` (three
  textures of 128 KiB), `Texture slots in use: 3 of 48, 384 KiB`, a draw
  time of 3.0 ms a frame and 3.9 ms the slowest, and no exception in the
  emulator log.
* A test page with 12 pictures (96 x 96 each) was scrolled fast for 3
  seconds with touch drags. The host log showed no picture request during
  the scroll, then `p7.png` and `p8.png` right after the release, the two
  pictures in view, and no other picture until the page moved again. The
  page drew in 2.6 ms a frame on average and 3.8 ms the slowest over the
  run.
* `about:memory` read `Worker on core 1 at 80 percent (80 in a burst, 30
  when quiet); the page stays on core 0.` right after a
  picture burst, and `at 30 percent` after ten quiet seconds, so both APT
  calls work and are checked. In Azahar the affinity mask call is not
  implemented, so the same line said `Core pin: not taken`. In the same
  run a YouTube video page opened from the visit history with its
  thumbnail, and the HOME tab went back to the YouTube start page.
* A test build with the linear reserve raised to 29 MiB forced the
  eviction: two pictures loaded, one 128 KiB texture stayed in the pool,
  and the first picture loaded again when it came back into view. The
  shipped build keeps the 4 MB reserve, so it only frees a texture when
  linear RAM is really low.
* The CSS box test page (a card with a border and a background, a code
  block, a quote, a table, a button) shows 23 lines. Its page read and
  layout took 350 ms on the emulator at 727 lines (30 copies of the
  blocks) and 431 ms at 2107 lines (90 copies). The line layout itself
  is about 0.06 ms a line, so 727 lines take about 43 ms and 2107 lines
  about 124 ms; the rest is the read of the page file on the emulated
  card.
* The picture test page has 4 pictures and 49 lines. The browser loaded
  3 of them by itself while the reader stood still, `about:memory` showed
  `Pictures kept from it: 3 of 24, about 328 KiB` (one 256 x 128
  texture for the big file, a small box for the tall file and the icon),
  and the page read took 316 ms, with one more read when the sizes of
  the files were known. The view stayed on the same picture through that
  read. Frame time stayed at 16 to 17 ms while the page scrolled.
* The picture test page has 20 pictures. IMAGES fetched 12 of them
  (the 12 slots) in about 8 s on the emulator, `about:memory` showed
  `Pictures kept from it: 12 of 12, about 768 KiB` (12 textures of
  256 x 128 RGB565, 65,536 bytes each), and the 13th to 20th stayed
  grey with no error. The page found 20 pictures and 41 links, and it
  took 301 ms to read and lay out.
* The mobile Wikipedia article about the United States is 3,270,554
  bytes. It shows 762 lines and 247 links in the app (the 3DS text width
  wraps more lines than the PC does), and it took about 2 s from the A
  press to the page, download included.
* A made page of 24,003,958 bytes with 258,907 links hits the line cap
  and the link cap on the PC, sets the cut flag, and parses in 0.85 s.
  The app shows "Page cut: the page is too big for this browser." for
  such a page.
* Cloud text, on the X profile page: the real page gave 200 lines and 71
  links of menu text. Touch CLOUD gave 107 lines and 70 links in 2916 ms
  (1745 ms on a second run), with the posts of the account. The address
  stayed `https://x.com/NintendoAmerica`, the button said CLOUD ON, and
  a second touch went back to the real page. RELOAD also went back.
  A page that is only a script app (`threads.net`) showed 1 line and
  the message "Page needs scripts. Touch CLOUD for its text."
* A page that the reader refuses keeps the page on screen:
  `example.com` gave "Cloud reader answered 403. Try again later."
* A server that answered 200 with no body showed "(empty page)", one
  line, with "Page loaded." and no error screen.
* A redirect loop (`/loop` sent 302 to itself): the page came back in
  under a second with "Too many redirects. The page sends the reader in
  a circle." and the loop stopped after 5 hops.
* A dead host showed its error page and the line "The console may be
  offline. Check Wi-Fi, then touch RELOAD." BOOK on a test page wrote
  `Edge page<TAB>http://127.0.0.1:8768/edge` to `bookmarks.txt` at once.
* The address keyboard could not be opened in this run: Azahar's NAND has
  no software keyboard title (`Could not load title=0x000400300000c002`),
  so the applet never came up and the emulator waited in it. The code
  around the applet is checked by reading it only.
* Reader fallback: with `readers=http://127.0.0.1:8767/busy/,http://
  127.0.0.1:8767/md/`, CLOUD asked the busy reader (429) and then the
  Markdown one (200). The text page came up with "Cloud text from
  127.0.0.1:8767: 16 lines, 0 links", one blank line between blocks and
  no picture tag.
* Reader pictures: with `mdimg=1` the same answer gave 17 lines and one
  picture item. With `mdimg=0` the picture item was gone.
* Custom reader first: with `cloud=http://127.0.0.1:8767/busy/x` the
  browser asked it (`?url=`, 429), then the prefix readers (429), then
  the Markdown reader (200), and showed its text. With
  `cloud=http://127.0.0.1:8767/proxy` one request came back and the page
  "Proxy answer" was shown.
* The address line and the line/link counters no longer overlap: the
  counters moved to the second line of the address box, because a long
  address covered them before.

The .3dsx file was used for these runs, because Azahar only starts .3dsx
files. The .cia carries the same code and the New 3DS header above.
* Headings draw larger: `h1` at 1.30 times the body size, `h2` at 1.18,
  `h3` at 1.08, and in a warm colour. Lists, quotes and rules draw as
  described above. The whole mobile Wikipedia article lays out in 0.02 s
  on a PC.
* A YouTube video page shows an empty picture box with its name. Touch
  IMAGES and the thumbnail draws in the page; touch the picture name and
  the viewer shows it whole. Both were checked.
* The page cache and the picture viewer now share one path. On a saved
  test page in Azahar, IMAGES fetched the picture once (one file in
  `media`), the page drew it, and A on the icon link opened the viewer
  at once from the loaded copy. After a fresh start, A on the icon
  before IMAGES fetched the picture for the viewer, and B went back to
  the page with its grey boxes.
* A test page with a 16 x 16 icon, a 24 x 24 icon, a 32 x 32 icon, a
  200 x 40 banner, a picture with no size and a link with an icon inside
  it was opened from the SD card in Azahar. The three small icons sat in
  the text with the words on both sides and a gap around them, the 24
  and 32 pixel lines grew to fit them, the banner got a line of 40 pixels
  and the picture with no size got the 300 x 124 box. IMAGES drew the
  pictures into the small boxes. The link around an icon kept its page
  address, and the underline ran under the words and the icon. Icons
  that sit inside a link, such as `<a><img></a>`, were dropped before
  this change; they show now. On the host, `<p>a <img 16x16> b</p>` gives
  the line "a     b" and the icon at x 12, so "b" starts behind the
  icon.
* The mobile Wikipedia article on the Nintendo 3DS (1,521,626 bytes, 2369
  links) loads in 3.1 s download, 1.6 s layout and 4.8 s to the first
  frame, and gives 4556 lines. A frame takes 17 ms at worst, so it
  scrolls smoothly. A reload takes 3.2 s in total. The page was measured
  with a small stage log that wrote `sdmc:/3ds/browser3ds/debug.log`; the
  log code was taken out again after the test.
* The same page with the size limit lowered to 1 MB shows the "Page too
  big" screen: "The page is 1485 KB. This browser can hold a page of up
  to 1024 KB." Then the test was put back at 12 MB.
* The page text now lives on the SD card. A 10 MB test page lays out on a
  PC as 367,834 lines with a peak of 21 MB of memory, in 0.42 s, with no
  cut. The same page on the commit before this change stopped at 40,000
  lines (the old line cap) with the same 20 MB peak, so the browser shows
  about nine times more page for the same memory. The line arrays now
  start small and grow, so a short page does not pay for a big one.
* A 12 MB test page (the biggest page the downloader keeps) lays out on a
  PC as 441,400 lines with a peak of 25 MB, in 0.72 s, with no cut.
* In Azahar the 10 MB page was put on the SD card as a saved copy and
  opened from the Saved pages screen: it drew its title, heading and
  paragraphs, and the D-pad scrolled it. `plain.tmp` was gone from the
  card after the layout. The Wikipedia page still loads (4558 lines) and
  link picking works: the picked link showed
  `https://en.wikipedia.org/wiki/Main_Page`, and A opened that page.
* A 2 MB video stream through the emulator runs at about 19 KB/s and hit
  the 60 s limit: the app showed "Can not get the video - Operation timed
  out after 58979 milliseconds with 1130496 out of 2058142 bytes
  received", and the half file was removed. The screen keeps drawing
  during a download.
* A `#section` address jumps to its line (line 1022 of 9224).
* Cookies were measured against a small test server on the PC, with two
  pages: one sends `Set-Cookie: session=abc123`, the other shows the
  `Cookie` header that it gets. In Azahar the first page set the cookie,
  and the next page showed `session= abc123`. The file
  `sdmc:/3ds/browser3ds/cookies.txt` then held
  `192.168.0.24  FALSE  /  FALSE  <end time>  session  abc123` (columns
  split by tabs). After the app was stopped and started again, the same
  page still showed `session= abc123`, so the session came from the file
  on the card. The file was 140 bytes with the test cookie. After a
  Wikipedia visit it held 8 lines: the 7 Wikipedia cookies and that test
  cookie.
* The mobile Wikipedia page still loads (4558 lines) and leaves seven
  cookies in the file: `WMF-Last-Access` for two servers,
  `WMF-Last-Access-Global`, `WMF-DP`, `GeoIP`, `NetworkProbeLimit` and
  `WMF-Uniq`, the last one a session name.
* Reader mode was measured in Azahar on the mobile Wikipedia page. The
  whole page starts with the menu ("Main page", "Random", "Nearby",
  "Create account", "Log in", "Settings"). After a touch on READER the
  page starts with the "Nintendo 3DS" title and the article text, and the
  status bar says "Reader: main text only." and the button says "READER
  ON". A second touch gives the whole page again. On Hacker News the status bar says "Reader: no main part on
  this page." and the page stays as it was.
* The same pages were read on the PC with the parser and the reader code,
  with these counts (lines and links, whole page first, reader second):
  mobile Wikipedia 3776/3586 lines and 2368/2276 links (98% of the text is
  in the main part); BBC News 2347/2072 lines and 425/336 links (90% of
  the text); Project Gutenberg 213/184 lines and 82/59 links (90% of the
  text); GBATemp 2339/2181 lines and 780/683 links, with no main part
  found, so only its `<nav>` and `<footer>` went; CNN Lite 306/299 lines
  and Hacker News 175/175 lines, with no main part.
* Nothing has been tried on a real 3DS.

YouTube mode, in Azahar:

* The start page opened `https://www.youtube.com/results?search_query=nintendo+3ds`.
  The search page listed the results, and the five tabs drew on the
  bottom screen in place of BACK / NEXT / RELOAD / TOP.
* A video page drew the thumbnail from i.ytimg.com, the title, the
  channel, 3:33, 1,845,676,404 views, the About text and the related
  list. The browser asked the Invidious server in `ytapi.txt` first,
  then Piped.
* The first Invidious answer was 147 KB and the 96 KB limit cut it, so
  the browser fell back to Piped. The limit is 200 KB now.
* With that fix, the Play part listed 144p, 240p, 360p and 480p from
  Invidious, each with a save link, and the 480p cap held. Those four
  are video-only DASH pieces: the player said "No video track" after
  the download. The stream list now keeps only complete files that the
  player can read, so the Play part holds the 360p stream alone.
* A 2 MB stream downloaded at about 30 KB/s. The progress screen with
  "Press B to stop" drew and stayed live.
* With `ytq=2` (240p) the details page kept its title, channel,
  thumbnail, About and Related parts, and the Play part said that the
  quality setting may be too low. The setting no longer hides the
  details page (the API answer is kept even when no stream fits).
* Subscribe wrote `UC... TAB Rick Astley TAB Rick Astley` to
  `yt-subs.txt`. SUBS listed the channel. HISTORY listed both opened
  videos with their channel names. `about:yt-subs` and
  `about:yt-history` are the addresses of the two tabs.
* The settings page showed the YouTube part: "Quality: 480p. 480p |
  360p | 240p", "API servers: 2, from ytapi.txt", the file format in a
  `pre` block, and "Use the built in servers". A quality link saved
  `ytq=` to settings.txt.
* The channel page loaded 60 videos from the Invidious answer on the
  host. In the emulator the same request answered nothing at that
  moment, and the page said "No videos. The public API may be down or
  busy."
* B during the download did not stop it in that run: the transfer kept
  going. The transfer loop does check for B, so this needs a second
  look on a link with a steady speed.
* A 144p DASH file that was opened from the media page said "No video
  track" at once, with no freeze.

Video and sound, in Azahar:

* Azahar has no `mvd:STD` service. The log shows `GetServiceHandle ...
  service=mvd:STD delayed`, and that answer never comes, so the app
  waits in `mvdstdInit` and stops answering; a New 3DS has the service,
  so this is an emulator limit. The H.264 path was not tried, because no
  real console was available. Pressing play on `mov_bbb.mp4` in Azahar
  leads to that wait: the last page stays on the screen and the buttons
  do nothing. Use the emulator's own stop button.
* `ndsp` needs the DSP firmware on the card. Without
  `sdmc:/3ds/dspfirm.cdc` the player shows "No sound system - The DSP
  did not start. It needs sdmc:/3ds/dspfirm.cdc" and keeps the file.
* Azahar's HLE DSP takes a file of 0 bytes as its firmware (the log
  shows `LoadComponent ... size=0x0`), so an empty file with that name
  is enough to try the sound code in the emulator. A real console needs
  the firmware that Luma3DS writes.
* With that file, a 3 s WAV (44,100 Hz, stereo, PCM16) played to its
  end. The DSP line in the log ran from the start to the end of the
  file, and the app returned to the Downloads page by itself with "The
  sound ended.".
* The DSP channel takes the WAV's own rate, clamped to 8000..48000 Hz;
  a file with a rate outside that band plays at 44100. A seek clears the
  queued sound before the new frames go in, so no old block plays on.
* A 20 s WAV showed 0:20 and 3445 KiB. RIGHT jumped from 0:01 to 0:11.
  UP three times gave "UP / DOWN volume: 10 of 10". A showed "Paused"
  with the time held, a second A went on, and B went back to the page
  with "Stopped.". The top screen showed the file name, the times, the
  progress bar and the format line (44100 Hz, stereo, PCM16).
* In this Azahar run the sound took about twice the length of the file:
  a 3 s WAV held the DSP open for about 6 s. The app sets 44,100 Hz with
  `ndspChnSetRate`; the slow clock is the emulator's. A real console was
  not tried.
* This PC gave the emulator no audio output, so the tone itself was not
  heard. The position and the end of the file were checked on the
  screen and in the log.
* A file that is not PCM WAV (for example MP3 in a WAV box) is refused
  with "Not a WAV file", and the file stays in `media/`.
* A 3 s WAV with a 3 s `LIST` chunk after the sound ended at its own
  3 s mark (about 6 s of wall time on the slow emulator clock), so the
  player stops at the data chunk and does not play the tag as noise.

Streams and the cache, in Azahar:

* The YouTube test video page loaded from the public API: the title, the
  channel, 3:33, 1,845,807,135 views, the thumbnail picture, the About
  text and a Play part with one `360p MP4` file (the setting was 360p,
  and the list kept only a complete file that the player can read).
* A touch on that file's `save` link started the download, and B after
  1.5 s gave "Can not save the video - Cancelled." No half file stayed
  in `media/`; the folder held only the files from earlier runs.
* A full stream download was not run: the 3:33 file is many MB and the
  emulator's link is slow. The cancel path, the stream list and the
  saved-file cleanup were checked instead.
* A cache hit reports 0 ms and the message "From cache." (seen in the
  Azahar run); a network load of the same 509-line page took 3221 ms,
  and its read and layout 1186 ms. After the tag numbers went in, the
  same page gave 509 lines and 136 links again and drew in 2.9 ms a
  frame (3.9 ms the slowest) at 62 frames a second, with 2793 KiB of
  heap used and 29.4 MiB of linear RAM free.
* With the request log on, `net.log` held one line for the page:
  `PAGE https://en.wikipedia.org/wiki/Nintendo_3DS -> ok, status 200,
  1521626 bytes, 1804 ms`. The same page after the parsing fast paths
  read and laid out in 1186 ms, the same as before them: this page is
  dominated by the line layout, not by the scan.
* The 360p stream of the test video downloaded in full: 11,829,048 bytes
  in 6423 ms, saved as `media/video.mp4`.
* The thumbnail came from the fitted-picture cache on two visits: the
  request log held no line for `i.ytimg.com`, so the host was not asked.
* B during a stream download stopped the fallback: the status said
  "Stopped.", the log held one `FILE` line ending `Cancelled.`, no second
  stream started and no half file stayed in `media/`.
* Malformed page: a page with unclosed tags, an unclosed quote, a 5000
  byte attribute, `width=999999999`, `colspan=99999` and 50 levels of
  nesting read and drew without a fault. A meta refresh with a delay of
  999999999 s was not followed.
* Many links: a page with 25000 links stopped at 8192 addresses and said
  "Page cut". The draw stayed at 3.7 ms a frame.
* Hostile JSON: an API answer of 16 MB with 3000 stream objects, a 9000
  byte title and a 5000 byte stream address was cut at the answer cap and
  read without a fault; the video page said "No stream found".
* Cache cap: the cache started with 30 entries of 1 MB (30 MB) and an
  index; at startup it pruned to 24 entries (23.1 MB) and removed the
  files the index lost. The folder stayed under 24 MB.
* Atomic writes: a full stream download left `media/video.mp4` (11,829,048
  bytes) and no `.tmp` file. Toggling Diagnostics wrote `settings.txt`
  with `debug=1` and back to `debug=0`, with no temp file left.
* Idle: after 5 s with no key, a DOWN press scrolled the page and updated
  the status line. The memory page showed 17.0 ms last and 16.5 ms on
  average: 60 frames a second with a draw of 3.1 ms.
* Automatic pictures on an idle page: a 4-line page with one 120x80
  picture was left untouched; the picture loaded by itself about a second
  after the page, and the server logged the request. The picture drew in
  its box, and the status line stayed "Page ready."
* Cache temp files: a `c....bin.tmp` left in the cache folder was removed
  at the next start, and the folder kept its live entry.
* Resume after a cut: a test server sent 500,000 of 2,000,000 bytes and
  closed. The browser asked for the rest with a range request, got a 206
  answer and saved the full 2,000,000 byte file, with no `.tmp` left.
  The Saved page reported 2,000,000 bytes, and the next page and picture
  in the same session came back with status 200, whole.
* Cancel: a page on an address that never answers was opened, and B was
  pressed 2 s later. The log said `PAGE http://10.255.255.1/ -> failed,
  status 0, 0 bytes, 3059 ms: Cancelled.`, and the page that was on screen
  came back with "Stopped.".
* Error recovery: a dead host showed its error page with the reason, and
  the next page opened and drew as usual.
* Rapid switching: twelve A/B cycles on two test pages, 0.5 s apart, left
  the app up on the first page with its link picked again, and the history
  file held each address once.
* History writes: four visits from a quick run made four lines, newest
  first, with no repeat, one write after the quiet seconds.
* Not exercised in this run: the settings write after a toggle (the taps
  on the settings page did not reach a toggle), the sound screen pause
  draw, and the picture load that a tap cancels (the test pages had no
  pictures). All three are checked by reading the code.
* Failing hosts: a dead server was tried twice, 32 s apart. The log held
  `host hold: 127.0.0.2 for 30 s (1 in a row)`, then `for 60 s (2 in a
  row)`; a good server in the same list answered at once.
* Outline overlay: with the outline open, A jumped to the heading, X did
  nothing (no reload), B closed it with "Outline closed.", and the page
  behind it kept its place.
* Selection memory: a link was picked, opened, and closed with B. The
  page came back from the cache at its line with the same link picked
  (`Link: http://127.0.0.1:8765/page2.html`).
* Cut between remove and rename: a settings file was removed and only
  `settings.txt.tmp` was left; the next start put the temp copy back as
  `settings.txt`, and the settings kept their values.
* Playback could not be checked in Azahar: the emulator does not answer
  the `mvd:STD` service request (its log says `delayed`), so the player
  waits in the decoder start and the screen stays on the download bar.
  The stream fallback and the sound track fallback are therefore checked
  by reading the code, not in the emulator. On an Old 3DS the decoder
  start returns an error and the fallback saves the sound track. The same
  reason leaves the 256 KB read-ahead without a measured frame time: it
  only runs inside the player, and the player can not start here.
* The thumbnail of the test video came from the fitted-picture cache: a
  128 x 72 entry of 18,436 bytes in `cache/`. The next visit drew it
  again without a new file, so the host was not asked a second time.
* Failover: a server on the test PC accepted the request and sent
  nothing, and `ytapi.txt` put it first. The video page was complete
  after 15 s, so the 8 s API silence limit moved the request to the
  second server (the old 20 s limit would still have been waiting). The
  `Play` part still showed the 360p MP4 with its `save` link.
* A 3 s WAV played to its end again and said "The sound ended."
* The memory ladder said "normal" on the Wikipedia page with the heap
  at 487 KiB free and 29.4 MiB of linear RAM free, and the pictures
  still loaded by themselves. The tight step was not reached in the
  emulator: it needs linear RAM below 4.25 MiB or the heap below
  192 KiB, and this page stayed far above both lines.
* The YouTube page drew its thumbnail again from the fitted-picture
  cache: the 18,436-byte entry kept its old time and no new cache file
  appeared, so the host was not asked.
* The Play part of the video page still showed the 360p MP4 with its
  `save` link, and the page drew in 3.1 ms a frame.
* A held touch on DOWN lit the button at once and the page moved only
  when the finger lifted, so the press shows before the action.
* A drag from y 200 to y 90 on the bottom screen moved the page down
  about 3 percent of 509 lines, at the three-lines-a-frame limit, and
  the short flick after it stayed on the page. The reverse drag came
  back to the old place. A drag that started on a button did not press
  it, so a scroll cannot open a page by accident.
* A video page opened again from Back / Forward was on screen in under
  0.5 s, from the RAM cache, with its thumbnail from the fitted-picture
  cache. The status "from cache" was replaced at once by the automatic
  picture load, so the time is the evidence, not a message.
* The 3 s WAV started in 0.15 s (the three buffer pre-fill) and played to
  "The sound ended." with no stall word in between.
* EXIT closed the app cleanly: the DSP shut down, the process was cleaned
  up, and the emulator log held no crash or assert line.
* Sleep and wake up could not be tried: Azahar 2127.1 ignores the HOME
  and POWER flags of its RPC, and it has no lid control, so no suspend
  event reached the app. The hook compiles and is registered, but its
  sleep path has no test yet. A real console is the test for that.
* The same Wikipedia page (509 lines, 136 links, 4 pictures) used
  2992 KiB of heap before the address interning and 2793 KiB after it;
  the picture table change is part of that gain.
* A page with 779 links (gbatemp.net, 2421 lines) opened from a
  Wikipedia link and Back returned to Wikipedia at the same line with
  its links still working. No address was freed early.
* The picture table was tested from a start of 2 entries: the four
  pictures of the Wikipedia page grew it and all four loaded.
* The WAV played twice on the 16 KiB audio stack and said "The sound
  ended." both times; linear RAM stayed at 29.3 MiB, which is the ring
  kept for the session. The event wake of the sound worker came after
  that run and was not played back in the emulator: a WAV play link did
  not open from the download list in this session, so the change is
  checked by reading the ring and event logic only.
* After 12 page-downs through the Wikipedia article, 1 texture slot was
  in use (128 KiB) and the page drew in 2.9 ms a frame. The eviction
  step did not run: it needs linear RAM below 4.25 MiB, and this run
  stayed at 29.4 MiB, so the visible-texture guard is unverified.
* A test page on the PC had the same picture in two `<img>` tags, and a
  second page used it again. The host log showed one `GET /pic.png` for
  all three places, and the memory page showed 1 texture slot of
  128 KiB, so the slot is shared and survives a page change.
* A YouTube video was opened from the visit history (network fetch),
  then the HOME and SUBS tabs were touched, then the video again from
  the YouTube history. It came back in under 2 s from the RAM cache with
  its 360p Play link and About text, so a tab switch and a mode switch
  keep the page state. Back from the video to a web page put the normal
  buttons back and cleared the stream list; the next visit rebuilt it.
* That run ended at 3071 KiB of heap used (1284 KiB free, 4356 KiB in
  all); the highest heap seen was 3072 KiB, with 29.1 MiB of linear RAM
  free.

## Controls

| Input | Action |
| --- | --- |
| D-pad up / down | Scroll one line |
| D-pad left / right | Pick the previous / next link |
| L / R | Pick the previous / next link (in the section list: page it) |
| A | Open the picked link |
| B | Back (in the section list: close it) |
| B (while a page loads) | Stop the download |
| START (while a page loads) | Stop the download and open the address box at once |
| Y | Forward |
| X | Reload |
| ZL / ZR | Page up / page down |
| START | Type an address or search words |
| SELECT | Quit |
| Touch | Buttons on the bottom screen (IMAGES loads the pictures of the page, FEED opens its feed, LITE opens the light or the full site, BOOK saves a bookmark, SAVE keeps an offline copy, HIST shows history, SECTIONS lists the headings, SETTINGS opens the settings page, FILES lists the downloads). A button lights while the finger is on it and acts when the finger lifts |
| Drag on the bottom screen | Scroll the page, at most three lines a frame; a quick drag adds a flick, also capped at three lines a frame |
| Touch READER | Keep only the main text of the page (the button says READER ON; touch again for the whole page) |
| Touch CLOUD | Read a script page through the cloud reader (touch again for the real page) |
| Touch FEED | Open the feed of the page, when the page has one |
| Touch LITE | Open the light version of the page, or the full version |
| Touch SEARCH | Fill the search box of the page and send it |
| Touch FIND | Type words, jump to each match on the page |
| Touch a YouTube tab | BACK, HOME, SEARCH, SUBS or HIST, on a YouTube page |

In the video player: A pauses, B stops, LEFT / RIGHT jump 10 seconds.
In the sound player: A pauses, B stops, LEFT / RIGHT jump 10 seconds, and
UP / DOWN set the volume (0 to 10).

On the start page, press START and type `example.com`, or type words to search.

On a site that has a search box, the bottom screen says "Search box ready".
Touch SEARCH, type the words, then touch Search in the keyboard. The browser
opens the result page, and Back returns to the page you were on.

## Files

```
Makefile              build file for devkitPro
source/main.c         screens, input, history, app state, pic_make (one
                      path for every picture: fetch, decode, tile, upload)
source/html.c/.h      HTML to text, links, search forms, line wrapping
source/block.c/.h      adblocker: blocked servers, tracking tags, settings
source/marks.c/.h      bookmarks and visit history files
source/saved.c/.h      offline copies of pages
source/reader.c/.h     the main article of a page, without the menus
source/css.c/.h       the small CSS engine: hide, bold, small, large
source/js.c/.h        the small JavaScript engine: write, hide, title, move
source/text.c/.h      UTF-8, HTML entities, Latin-1 to UTF-8
source/url.c/.h       URL resolve, normalize, percent encoding
source/img.c/.h       picture decode (stb_image), fit, GPU tile order
source/mp4.c/.h       MP4 video track, sound track, for the players
source/player.c/.h    H.264 video on the top screen (no sound)
source/audio.c/.h     WAV sound on ndsp: ring of buffers, worker thread
source/yt.c/.h        YouTube pages from Piped / Invidious JSON
source/stb_image.h    JPEG, PNG, GIF and BMP decoder (public domain)
source/net.c/.h       libcurl download, TLS check, SOC setup
source/feed.c/.h      RSS and Atom feeds to a page
source/lite.c/.h      heavy sites to their light version
proxy/server.js       your own cloud reader, for Node 18+
proxy/worker.js       the same reader as a Cloudflare Worker
proxy/README.md       how to run and deploy the reader
data/cacert.pem       root certificates, copy to the SD card
resources/cia.rsf     app permissions for the .cia build
resources/banner.png  Home Menu banner art (256x128)
resources/banner.wav  silent banner tune (the menu plays one when picked)
```

`html.c` holds two stages, HTML to text and text to lines. `text.c` and
`url.c` each hold one job.

The browser keeps its own files in `sdmc:/3ds/browser3ds/`:
`settings.txt` (start page, search engine, theme, adblock mode, YouTube
quality), `cookies.txt`, `page.html` and `plain.tmp` (the page that
loads), `bookmarks.txt`, `history.txt`, `saved.txt`, `yt-hist.txt` and
`yt-subs.txt` (YouTube history and subscriptions), `ytapi.txt` (your
own YouTube API servers, optional), and the `saved` and `media`
folders. A page can link to the read-only built-in pages, but only the
built-in pages themselves use the action links (`about:dl-del` and the
like), so a web page cannot clear your data.

## License

MIT. See `LICENSE`.

## Design notes

* `html.c`, `text.c` and `url.c` have no 3DS dependency. They build on a PC with
  any C compiler, so the page parser can be tested without the console.
* Links store the byte range of their own text. The wrapper records the pixel
  box while it builds each line, in one pass over the text.
* Character widths are measured once at start-up with citro2d, then used for
  the line wrapping, so the text fills the 400 pixel screen.
* The page text is scanned for `<a href>` before layout, so each link keeps its
  pixel box and the picked link is highlighted across wrapped lines.
