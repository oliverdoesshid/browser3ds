# Browser 3DS

A small web browser for the Nintendo 3DS. It downloads pages over HTTP and
HTTPS, then shows the text and the links. It is a text browser, in the style of
Lynx, not a full web engine.

On a New 3DS or a New 2DS XL the app asks for the fast CPU mode (804 MHz) when
it starts. The .cia file also asks for it in its header, so the system can
choose the fast mode at launch. On the older models both requests do nothing,
and the app still runs at 268 MHz.

## Screenshots

Screens from the Azahar emulator.

![The start page](docs/start-page.png)

*The start page. Press START to type an address or some search words.*

![A Wikipedia article](docs/wikipedia.png)

*The English Wikipedia article about the United States (mobile site).*

## What it does

* Opens any http or https address. Plain http works even when the
  certificate file is missing; https needs it.
* Follows redirects and relative links.
* Follows links that jump inside a page (`#section`). The browser scrolls
  to the matching line and does not download the page again.
* Keeps a back and forward history.
* Shows the page text, wrapped to the 3DS screen.
* Reads UTF-8 pages and converts Latin-1 and Windows-1252 pages to UTF-8.
* Collects the links and lets you walk through them and open them.
* Lists `<video>` and `<audio>` files as `[video]` / `[audio]` links
  (`[media]` for a bare `<source>` or `<embed>`).
  Opening one saves it to `sdmc:/3ds/browser3ds/media/` (up to 200 MB).
  Typing the address of a media file saves it the same way.
* Blocks ad and tracker servers, like uBlock Origin Lite. Type
  `about:adblock` for the settings: Off, Basic, or Complete.
  Complete also cuts tracking tags (`utm_*`, `fbclid`, ...) from links.
* Collects GET search forms, so the site search works from the console.
* Has a search box (words go to DuckDuckGo Lite).
* Uses the search box of a page. Touch SEARCH, type the words, and the
  browser sends them to the page form. This works with GET forms, which
  most site search boxes use.
* Touch buttons on the bottom screen.
* Checks the TLS certificate of secure sites. It does not accept a broken
  certificate.

## What it cannot do

This part is important, so it is plain: **no browser that you write from
scratch on the 3DS can show every website.** The 3DS has a 268 MHz ARM11 CPU
and 128 MB of RAM. This browser therefore has hard limits:

* It does not run JavaScript. Pages that build their text with JavaScript
  (YouTube, Gmail, X, most shops) show very little or nothing.
* It shows no images, CSS layout, cookies or logins.
* It does not play video or sound. It saves a direct video or audio file
  to the SD card instead of playing it. Pages that build their player
  with JavaScript (YouTube, Twitch, most shops) show very little or
  nothing.
* Forms work only when they use GET (a plain address query) and hold a text
  field. Forms that use POST, forms with a password field, checkboxes and
  buttons are not used. The browser keeps one form per page. It prefers a
  field declared as `type="search"`, then a field named like a query
  (`q`, `search`), then the first form.
* Old TLS only. The 3DS TLS library speaks TLS 1.2 at best, so a site that
  accepts only TLS 1.3 does not answer.
* While a page downloads it goes to `sdmc:/3ds/browser3ds/page.html`, not
  to the memory. The app then reads that file in parts. A page is cut only
  at 24 MB, 40,000 lines or 4000 links. A link with an address longer than
  511 characters is shown as plain text, not as a link.
* A `#section` link works only when the page marks the section with an
  `id` or a `name`. The browser keeps up to 4000 sections, with names up to
  95 characters. When a section link finds no target and the page was cut,
  the browser says so.
* It is slow on heavy pages (several seconds).

Text-first sites work well: Wikipedia (mobile), Hacker News, Gutenberg,
documentation sites, blogs, forums, government and news text pages.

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
   when `makerom` is on the PATH (see below).

### The .cia file

`browser3ds.cia` starts from the Home Menu like a game. It shows a banner
with the Browser 3DS art while the tile is picked. It needs
[makerom](https://github.com/3DSGuy/Project_CTR/releases): download the
`makerom` zip for your system, and put `makerom` (or `makerom.exe`) in the
same `tools/bin` folder as `3dsxtool`. If `make` cannot find makerom, it
skips the .cia and still builds the .3dsx.

The .cia does not give the browser a faster CPU than the .3dsx. On a New
3DS both ask for the 804 MHz clock, and the .cia asks for it in its file
header as well as at runtime. On an Old 3DS the clock stays at 268 MHz.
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
  so on), the same as a game.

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

Checked on 10 December 2026 in the Azahar emulator:

* `azahar -i browser3ds.cia` prints `Installed CIA successfully.` It
  writes the title to the emulated SD card, in the folder
  `title/00040000/0ff3d500`, with a content file of 647,680 bytes.
* `ctrtool` reads the .cia as title `000400000FF3D500`, app memory 64 MB,
  CPU speed 804 MHz for a New 3DS, and the L2 cache on.
* Azahar only takes a .cia with `-i` (install). It does not start one.
  The .cia itself has not been run in the emulator. The same code ran
  from the .3dsx, and the .cia holds it in the same form.
* The address keyboard with its Open and Cancel buttons, the touch buttons,
  the page search box, a `#section` jump and back/forward all work.
* A 3.2 MB Wikipedia page (United States) gives 9224 lines and 4000
  links, with no cut. The file on the card is 3,269,965 bytes.
* A `#section` address jumps to its line (line 1022 of 9224).
* Nothing has been tried on a real 3DS.

## Controls

| Input | Action |
| --- | --- |
| D-pad up / down | Scroll one line |
| D-pad left / right | Pick the previous / next link |
| L / R | Pick the previous / next link |
| A | Open the picked link |
| B | Back |
| B (while a page loads) | Stop the download |
| Y | Forward |
| X | Reload |
| ZL / ZR | Page up / page down |
| START | Type an address or search words |
| SELECT | Quit |
| Touch | Buttons on the bottom screen |
| Touch SEARCH | Fill the search box of the page and send it |

On the start page, press START and type `example.com`, or type words to search.

On a site that has a search box, the bottom screen says "Search box ready".
Touch SEARCH, type the words, then touch Search in the keyboard. The browser
opens the result page, and Back returns to the page you were on.

## Files

```
Makefile              build file for devkitPro
source/main.c         screens, input, history, app state
source/html.c/.h      HTML to text, links, search forms, line wrapping
source/block.c/.h      adblocker: blocked servers, tracking tags, settings
source/text.c/.h      UTF-8, HTML entities, Latin-1 to UTF-8
source/url.c/.h       URL resolve, normalize, percent encoding
source/net.c/.h       libcurl download, TLS check, SOC setup
data/cacert.pem       root certificates, copy to the SD card
resources/cia.rsf     app permissions for the .cia build
resources/banner.png  Home Menu banner art (256x128)
resources/banner.wav  silent banner tune (the menu plays one when picked)
```

`html.c` holds two stages, HTML to text and text to lines. `text.c` and
`url.c` each hold one job.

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
