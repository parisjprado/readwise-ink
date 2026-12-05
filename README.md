# Readwise Ink

**Readwise Ink** is an open-source e-reader firmware with deep native **Readwise Books** integration, supporting ESP32-based e-ink readers starting with the **Xteink X3** and **Xteink X4 Pro**.

## Supported Devices

- **Priority 1 — ESP32-C3**: **Xteink X3** and Xteink X4 (`default` / `gh_release`)
- **Priority 2 — ESP32-S3**: **Xteink X4 Pro** (`x4pro` / `x4pro-gh_release`)
- **All Other Supported Boards**:
  - Xteink X4 Classic (`x4c` / `x4c-gh_release`)
  - BOOX Picco (`picco` / `picco-gh_release`)
  - Seeed reTerminal Sticky (`sticky` / `sticky-gh_release`)
  - M5PaperMono (`papermono` / `papermono-gh_release`)
  - Metalio E-Ink 4 (`metalio_eink4` / `metalio_eink4-gh_release`)
  - EEGO A4 (`eego_a4` / `eego_a4-gh_release`)
  - OnePage Reader (`onepage` / `onepage-gh_release`)

## Key Features

- **Readwise Login (Settings → Connectivity → Readwise Login)**:
  - **Manual Token Entry**: Type your personal Readwise Access Token directly on the device.
  - **QR Code Login**: Starts a local HTTP server (joining Wi-Fi or creating a `Readwise-Ink-Login` hotspot) and shows a scannable QR code so you can paste your token from your phone browser (`https://readwise.io/access_token`).
- **Two-Subsection Library**:
  - **Local**: Browse, search, group, and sort downloaded books (activate the selected tab to cycle Recent / Title / Author, or long-press Confirm on the tab bar to reverse sort order).
  - **Cloud**: Browse downloadable EPUB books uploaded to Readwise Books over Wi-Fi under two alphabetical subheadings — **Currently Reading** at the top and **Library** (Want to Read, Finished, Did Not Finish) below — ignoring leading articles (`The`, `An`, `A`). DRM/store purchases without a downloadable source are flagged on download; downloaded EPUBs auto-resume at your synced Readwise position and open straight from `/Readwise/` on the SD card.
- **Deep Readwise Books Sync**:
  - Tracks active reading time, pauses, page turns, and reading progress using the real-time clock (`TrustedTime`) with silent background checkpointing every 2 minutes to the SD card (no visible interruptions while reading).
  - Automatically uploads finished reading sessions (`POST /books/api/v1/sessions` with `started_at`, `ended_at`, `paused_seconds`, `percent_at_start`, `percent_at_end`, timezone, and device metadata — which Readwise Books uses to compute reading time, words read, and daily stats), Reader EPUB progress (`PATCH /api/v3/update/<doc_id>/`), and highlights across all offline books (`POST /api/v3/save/` with `/api/v2/highlights/` fallback) every time the device sleeps.
  - Durable offline queues (`/.crosspoint/readwise_sessions_queue.jsonl` and `/.crosspoint/readwise_pending_highlights.txt`) ensure offline sessions and highlights from every book upload on your next connected sleep or manual sync without losing reading stats.
  - In-reader **Sync with Readwise** pulls the latest progress from Readwise Books and offers to jump forward if another device is ahead.
- **Built-in Typography**:
  - Includes **Libron**, **Newsreader**, **Atkinson Hyperlegible Next**, and **Inter** reader fonts covering Western Latin (plus SD card/vector fonts for extended scripts).
  - Uses **Libron** as the default UI font everywhere (Settings, Home, Library, menus) with extended Latin, Cyrillic, Hebrew, Arabic, and Vietnamese coverage (plus SD/vector fallback for CJK/Indic scripts), with **Newsreader**, **Atkinson Hyperlegible Next**, **Inter**, or uploaded UI fonts (`.cpfont` families containing `8`/`10`/`12` pt sizes, or `.ttf`/`.otf` on PSRAM devices) selectable in **Settings → Display → UI Font**.
- **Top-Center Lockscreen Sync Indicator**:
  - When Readwise Ink locks/sleeps, your selected full-resolution lockscreen (`Cover`, `Custom`, `Transparent`, `Quick Resume`, `Dark`, `Light`, etc.) appears immediately with a subtle top-center status pill (`"Syncing..."` → `"Synced"` or `"Sync Failed"`) and then refreshes cleanly back to your untouched lockscreen without blank-screen flashes or ghosting.
- **Full Short & Long Press Button Customization (Settings → Controls → Advanced Actions)**:
  - Customize both **short press** and **long press** actions for **every physical button** on your device (Power, Side Up/Down, Back, Confirm, Left, Right).
  - Defaults to **Power Short Press = Sleep / Lock** for instant single-click lock and unlock.
- **Readwise R Branding**:
  - Features the Readwise R emblem across boot, sleep, and web transfer screens (black in light mode, white on black in dark mode).

## Building from Source

Requires [pioarduino PlatformIO Core](https://github.com/pioarduino/platformio-core) (pinned to `v6.1.19` in CI):

```bash
# Priority 1: Xteink X3 & X4 (ESP32-C3)
pio run -e default            # Development build
pio run -e gh_release         # Release build

# Priority 2: Xteink X4 Pro (ESP32-S3)
pio run -e x4pro              # Development build
pio run -e x4pro-gh_release   # Release build

# Other supported devices
pio run -e x4c                # Xteink X4 Classic
pio run -e picco              # BOOX Picco
pio run -e sticky             # Seeed reTerminal Sticky
pio run -e papermono          # M5PaperMono
pio run -e metalio_eink4      # Metalio E-Ink 4
pio run -e eego_a4            # EEGO A4
pio run -e onepage            # OnePage Reader
```

### Flashing

```bash
# Flash Xteink X3 / X4
pio run -e default -t upload

# Flash Xteink X4 Pro
pio run -e x4pro -t upload
```

### Running Host Unit Tests

```bash
cmake -S test -B build-tests
cmake --build build-tests -j$(nproc)
ctest --test-dir build-tests --output-on-failure
```

## License

MIT License. See [LICENSE](LICENSE) for details.
