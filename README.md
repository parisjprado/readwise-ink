# Readwise Ink

An **unofficial** open-source e-reader firmware for ESP32-based e-ink devices with native [Readwise Books](https://readwise.io/books) and [Readwise Reader](https://readwise.io/read) integration.

> **Note:** This is a personal passion/hobby project and is **unofficial** firmware. It is not affiliated with or endorsed by Readwise, CrossPoint, BookFusion, or Xteink. **Use at your own risk.**

## Important Limitations & Device Status

- **DRM-free uploads only**: Readwise Ink can **only** download, read, and sync **DRM-free EPUBs that you upload manually** to Readwise Books and/or Readwise Reader. It **cannot** download or read DRM-protected books purchased from the Readwise Books store (store/DRM titles are clearly labeled **DRM** with a locked-book icon in the Cloud library).
- **Tested hardware**: So far, this firmware has **only been tested on the Xteink X3**. Testing on the **Xteink X4 Pro** is planned soon. All other CrossPoint-supported boards are currently **untested** — flash and use at your own risk.

## Features that differentiate Readwise Ink from Crosspoint and other forks

- **Readwise Login (`Settings → Connectivity → Readwise Login`)**:
  - **Manual Token Entry**: Type your personal Readwise access token directly on the device.
  - **QR Code Login**: Starts a local HTTP server (joining Wi-Fi or creating a `Readwise-Ink-Login` hotspot) and displays a scannable QR code so you can paste your token from your phone browser (`https://readwise.io/access_token`).
- **Two-Subsection Library (`Local` & `Cloud`)**:
  - **Local**: Browse, search, group, and sort books on your SD card (activate the selected tab to cycle Recent / Title / Author, or long-press Confirm on the tab bar to reverse sort order).
  - **Cloud**: Browse your Readwise Books EPUBs over Wi-Fi under two alphabetical subheadings — **Currently Reading** at the top and **Library** (Want to Read, Finished, Did Not Finish) below — ignoring leading articles (`The`, `An`, `A`). Download DRM-free uploads straight to `/Readwise/` on the SD card (auto-resuming at your synced Readwise position); non-downloadable DRM/store purchases are labeled **DRM** with a locked-book icon.
- **Two-Way Readwise Books Sync**:
  - Tracks active reading time, pauses, page turns, and reading progress using `TrustedTime` with silent background checkpointing every 2 minutes to the SD card.
  - Uploads finished reading sessions (`POST /books/api/v1/sessions`), syncs Reader EPUB progress (`PATCH /api/v3/update/<doc_id>/`), and uploads highlights across all offline books (`POST /api/v3/save/` with `/api/v2/highlights/` fallback) on sleep — skipping Wi-Fi and sync when a book was opened without reading further, and never moving a newer remote position backward.
  - **Progress Sync (`Settings → Connectivity → Readwise Login → Progress Sync`)**: Choose **Auto** (automatically pulls or pushes whichever side moved or is further ahead, or long-press **Sync with Readwise** to choose manually) or **Manual** (always prompts you to Push or Pull when Readwise has a recorded position; **Sync On Sleep** always runs automatically).
  - Durable offline queues (`/.crosspoint/readwise_sessions_queue.jsonl` and `/.crosspoint/readwise_pending_highlights.txt`) preserve offline sessions and highlights until your next connected sync.
- **Top-Center Lockscreen Sync Indicator**:
  - Displays your selected full-resolution lockscreen immediately on sleep with a minimal top-center status pill (`"Syncing..."` → `"Synced"` / `"Sync Failed"`), then refreshes cleanly back to your lockscreen without blank-screen flashes or ghosting.
- **Built-in Typography**:
  - Includes **Libron**, **Newsreader**, **Atkinson Hyperlegible Next**, and **Inter** reader fonts, with **Libron** as the default UI font everywhere (plus SD card/vector font support).
- **Full Short & Long Press Button Customization (`Settings → Controls → Advanced Actions`)**:
  - Customize short-press and long-press actions for every physical button (defaults to **Power Short Press = Sleep / Lock**).
- **Readwise R Branding**:
  - Features the Readwise branding in place of Crosspoint's for uniformity and polish. This does not mean Readwise Ink is an official Readwise product. It's just a design choice on my part.

## Requirements

- A supported ESP32 e-ink reader (**tested on Xteink X3**; Xteink X4 Pro testing planned; all other CrossPoint boards untested)
- A **Readwise Books / Reader** account and personal access token from [readwise.io/access_token](https://readwise.io/access_token)
- **DRM-free EPUB** files uploaded manually to Readwise Books and/or Readwise Reader

## Installation & Flashing

### Web Flasher (Recommended)

You can flash Readwise Ink `.bin` firmware files directly from your browser using the existing **CrossPoint firmware flashing web app**:

- **[https://crosspointreader.com](https://crosspointreader.com)**

Connect your e-reader over USB, open [crosspointreader.com](https://crosspointreader.com), select the firmware binary for your device, and follow the on-screen flashing instructions.

### Flashing from Source (PlatformIO)

```bash
# Xteink X3 / X4 (ESP32-C3) — tested on Xteink X3
pio run -e default -t upload

# Xteink X4 Pro (ESP32-S3) — testing planned
pio run -e x4pro -t upload
```

## Configuration & Usage

1. Open **Settings → Connectivity → Readwise Login** on your device.
2. Visit [readwise.io/access_token](https://readwise.io/access_token) to copy your personal Readwise access token.
3. Sign in using **QR Code Login** (scan with your phone to paste the token) or **Manual Token Entry**.
4. Optionally configure **Progress Sync** (`Auto` or `Manual`) under **Settings → Connectivity → Readwise Login**.
5. Open **Library → Cloud** to browse your Readwise Books EPUBs and download any DRM-free uploads over Wi-Fi. Books purchased with DRM from Readwise Books will appear with a **DRM** badge and locked-book icon and cannot be downloaded.
6. Read normally — locking/sleeping your device automatically syncs your latest reading session, progress, and highlights when you have made progress.

## Supported Build Targets

| Target | Device | Testing Status |
| --- | --- | --- |
| `default` / `gh_release` | Xteink X3 & X4 (ESP32-C3) | **Tested on Xteink X3** (X4 untested) |
| `x4pro` / `x4pro-gh_release` | Xteink X4 Pro (ESP32-S3) | Planned soon (currently untested) |
| `x4c` / `picco` / `sticky` / `papermono` / `metalio_eink4` / `eego_a4` / `onepage` | Other CrossPoint-supported boards | Untested (use at your own risk) |

## Building from Source

Requires [pioarduino PlatformIO Core](https://github.com/pioarduino/platformio-core) (pinned to `v6.1.19` in CI):

```bash
# Xteink X3 & X4 (ESP32-C3)
pio run -e default            # Development build
pio run -e gh_release         # Release build

# Xteink X4 Pro (ESP32-S3)
pio run -e x4pro              # Development build
pio run -e x4pro-gh_release   # Release build

# Other supported devices (untested)
pio run -e x4c                # Xteink X4 Classic
pio run -e picco              # BOOX Picco
pio run -e sticky             # Seeed reTerminal Sticky
pio run -e papermono          # M5PaperMono
pio run -e metalio_eink4      # Metalio E-Ink 4
pio run -e eego_a4            # EEGO A4
pio run -e onepage            # OnePage Reader
```

### Running Host Unit Tests

```bash
cmake -S test -B build-tests
cmake --build build-tests -j$(nproc)
ctest --test-dir build-tests --output-on-failure
```

## Acknowledgments

Readwise Ink would not exist without the work and inspiration of several great projects and teams:

- **The [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) team and community** for creating and maintaining the open-source CrossPoint firmware, the FreeInk SDK, and the web flasher at [crosspointreader.com](https://crosspointreader.com) that this project is built directly on top of.
- **The [BookFusion](https://www.bookfusion.com/) team** for **BookFusion Ink**, which directly inspired the minimal two-way push/pull progress sync workflow and overall e-ink UX polish. BookFusion Ink also provided a good reference point for implementation and workflow.
- **The [Readwise](https://readwise.io/) team** for building Readwise Books and Readwise Reader and for publishing the [Readwise Books API](https://readwise.io/books_api) and [Readwise Reader API](https://readwise.io/reader_api) that make native e-reader integration possible.

*This is an unofficial community/hobby firmware and is not affiliated with or endorsed by Readwise, CrossPoint, BookFusion, or Xteink.*

## License

Readwise Ink and its combined firmware binaries are licensed under the [GNU General Public License v3.0](licenses/GPL-3.0.txt) (GPL-3.0). Original CrossPoint Reader code remains under the [MIT License](LICENSE), and third-party components, fonts, icons, and libraries retain their respective licenses (see [licenses/README.md](licenses/README.md)).
