#!/usr/bin/env python3
"""Regression checks for Readwise Ink branding, settings defaults, UI fonts, and sleep sync."""

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent


def check_settings_defaults() -> None:
    header = (ROOT / "src/CrossPointSettings.h").read_text(encoding="utf-8")
    assert "uint8_t shortPwrBtn = SLEEP;" in header, "Power short press should default to SLEEP"
    assert "uint8_t longPwrBtn = BTN_SLEEP;" in header, "Power long press should default to BTN_SLEEP"
    for field in [
        "btnUpShort", "btnUpLong", "btnDownShort", "btnDownLong",
        "btnBackShort", "btnBackLong", "btnConfirmShort", "btnConfirmLong",
        "btnLeftShort", "btnLeftLong", "btnRightShort", "btnRightLong",
    ]:
        assert f"uint8_t {field} = BTN_DEFAULT;" in header, f"Missing default for {field}"

    cpp = (ROOT / "src/CrossPointSettings.cpp").read_text(encoding="utf-8")
    for key in [
        '"longPwrBtn"', '"btnUpShort"', '"btnUpLong"', '"btnDownShort"', '"btnDownLong"',
        '"btnBackShort"', '"btnBackLong"', '"btnConfirmShort"', '"btnConfirmLong"',
        '"btnLeftShort"', '"btnLeftLong"', '"btnRightShort"', '"btnRightLong"',
    ]:
        assert cpp.count(key) >= 2, f"Expected serialize + deserialize for {key}"


def check_timezone_table_parity() -> None:
    tz_cpp = (ROOT / "src/util/Timezones.cpp").read_text(encoding="utf-8")
    table_body = tz_cpp.split("constexpr TimezoneInfo TABLE[] = {", 1)[1].split(
        "// Fixed offsets, no DST", 1
    )[0]
    named_count = len(re.findall(r'^\s*\{"[^"]+",', table_body, flags=re.MULTILINE))

    rw_cpp = (ROOT / "src/readwise/ReadwiseSessionQueue.cpp").read_text(encoding="utf-8")
    iana_body = rw_cpp.split("constexpr const char* IANA_ZONES[] = {", 1)[1].split("};", 1)[0]
    iana_entries = re.findall(r'"([^"]+)"', iana_body)
    assert len(iana_entries) == named_count, (
        f"IANA_ZONES count ({len(iana_entries)}) != Timezones TABLE named count ({named_count})"
    )


def check_device_info_coverage() -> None:
    dev_h = (ROOT / "src/readwise/ReadwiseDeviceInfo.h").read_text(encoding="utf-8")
    for expected_model in [
        "Xteink X3",
        "Xteink X4",
        "Xteink X4 Pro",
        "Xteink X4 Classic",
        "BOOX Picco",
        "reTerminal Sticky",
        "M5PaperMono",
        "Metalio E-Ink 4",
        "EEGO A4",
        "OnePage Reader",
    ]:
        assert f'"{expected_model}"' in dev_h, f"Missing Readwise device model: {expected_model}"


def check_branding_clean() -> None:
    en = (ROOT / "lib/I18n/translations/english.yaml").read_text(encoding="utf-8")
    assert 'STR_CROSSPOINT: "Readwise Ink"' in en
    assert 'STR_READWISE_LOGIN: "Readwise Login"' in en
    assert 'STR_LIBRARY_ON_DEVICE: "Local"' in en
    assert 'STR_LIBRARY_READWISE_BOOKS: "Cloud"' in en
    assert 'STR_CLOUD_SECTION_READING: "Currently Reading"' in en
    assert 'STR_BUTTON_CUSTOMIZATION: "Advanced Actions"' in en
    assert 'STR_READWISE_SYNCING: "Syncing..."' in en
    assert 'STR_READWISE_SYNCED: "Synced"' in en
    assert 'STR_READWISE_SYNC_FAILED: "Sync Failed"' in en

    for path in (ROOT / "lib/I18n/translations").glob("*.yaml"):
        for line in path.read_text(encoding="utf-8").splitlines():
            if ":" in line:
                _, val = line.split(":", 1)
                assert "CrossPoint" not in val and "Crosspoint" not in val, (
                    f"Residual CrossPoint branding in {path.name}: {line}"
                )

    for rel in [
        "src/network/html/HomePage.html",
        "src/network/html/FilesPage.html",
        "src/network/html/SettingsPage.html",
        "src/network/html/FontsPage.html",
        "src/network/html/PluginsPage.html",
        "src/network/html/RunnerPage.html",
        "src/network/html/shared/Header.html.inc",
        "src/network/html/shared/Footer.html.inc",
    ]:
        text = (ROOT / rel).read_text(encoding="utf-8")
        assert "CrossPoint Reader" not in text, f"Residual CrossPoint Reader in {rel}"


def check_lockscreen_sync_top_center_overlay() -> None:
    overlay_h = (ROOT / "src/activities/boot_sleep/SleepSyncOverlay.h").read_text(encoding="utf-8")
    assert "drawTopCenterSleepStatusPill" in overlay_h
    assert "constexpr int topGap = 14;" in overlay_h
    assert "struct SleepSyncCapture" in overlay_h
    assert "HalMemory::allocatePsram" in overlay_h

    main_cpp = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
    assert "replaySleepSyncOverlay" in main_cpp
    assert "canAttemptReadwiseSleepSync" in main_cpp
    assert "WIFI_FAST_SCAN" in main_cpp
    assert "WiFi.disconnect(false);" in main_cpp
    assert "quickResumeFrameReady" in main_cpp
    assert "STR_READWISE_SYNCING" in main_cpp
    assert "STR_READWISE_SYNCED" in main_cpp
    assert "STR_READWISE_SYNC_FAILED" in main_cpp
    assert "drawCenteredLockscreenSyncPopup" not in main_cpp
    assert "restoreLockscreenFrameBytes" not in main_cpp

    sleep_cpp = (ROOT / "src/activities/boot_sleep/SleepActivity.cpp").read_text(encoding="utf-8")
    assert '#include "SleepSyncOverlay.h"' in sleep_cpp
    assert "drawTopCenterSleepStatusPill" in sleep_cpp
    assert "drawSleepPopupPreservingFrame" not in sleep_cpp
    assert "STR_ENTERING_SLEEP" not in sleep_cpp


def check_security_and_boot_and_logo() -> None:
    prot = (ROOT / "src/network/ProtectedPaths.h").read_text(encoding="utf-8")
    assert '"/.crosspoint/readwise.json"' in prot, "readwise.json must be in SENSITIVE_FILES"

    boot = (ROOT / "src/activities/boot_sleep/BootActivity.cpp").read_text(encoding="utf-8")
    assert "SETTINGS.screenInverted" in boot and "renderer.invertScreen()" in boot

    epub_act = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text(encoding="utf-8")
    assert "readwise::sleepBookMoved(srcPath, dstPath)" in epub_act

    # Verify Logo120.h is pre-rotated 90 deg CCW for Portrait drawImage():
    # under Portrait mapping (px = 119 - row, py = col), the upright Readwise R
    # has a vertical left stem (more black ink in the left half px < 60 than px >= 60).
    logo_h = (ROOT / "src/images/Logo120.h").read_text(encoding="utf-8")
    logo_body = logo_h.split("{", 1)[1].split("};", 1)[0]
    hexes = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", logo_body)]
    assert len(hexes) == 120 * 15, f"Unexpected Logo120 byte count: {len(hexes)}"
    left_ink = 0
    right_ink = 0
    for row in range(120):
        px = 119 - row
        for col in range(120):
            byte = hexes[row * 15 + (col >> 3)]
            ink = ((byte >> (7 - (col & 7))) & 1) == 0
            if ink:
                if px < 60:
                    left_ink += 1
                else:
                    right_ink += 1
    assert left_ink > right_ink, (
        f"Logo120.h does not appear pre-rotated 90 deg CCW for Portrait (left={left_ink}, right={right_ink})"
    )


def check_fonts_cloud_and_settings() -> None:
    cps_h = (ROOT / "src/CrossPointSettings.h").read_text(encoding="utf-8")
    assert "enum FONT_FAMILY { LIBRON = 0, NEWSREADER = 1, ATKINSON = 2, INTER = 3, FONT_FAMILY_COUNT };" in cps_h
    assert "uint8_t fontFamily = LIBRON;" in cps_h

    rfs_h = (ROOT / "src/ReaderFontSizes.h").read_text(encoding="utf-8")
    for prefix in ("LIBRON", "NEWSREADER", "ATKINSON", "INTER"):
        assert f"{prefix}_14_FONT_ID" in rfs_h

    main_cpp = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
    assert "renderer.insertFont(UI_10_FONT_ID, libronUiUi10FontFamily);" in main_cpp
    libron_pos = main_cpp.index('{"Libron", &libronUiSmallFontFamily')
    newsreader_pos = main_cpp.index('{"Newsreader", &newsreaderUiSmallFontFamily')
    assert libron_pos < newsreader_pos, "Libron must be the first/default built-in UI font"
    assert '{"Atkinson Hyperlegible Next", &atkinsonUiSmallFontFamily' in main_cpp
    assert '{"Inter", &interUiSmallFontFamily' in main_cpp

    layout_py = (ROOT / "test/test_text_settings_layout.py").read_text(encoding="utf-8")
    assert "libron_ui_10_regular" in layout_py and "newsreader_ui_" not in layout_py
    font_ids_sh = (ROOT / "lib/EpdFont/scripts/build-font-ids.sh").read_text(encoding="utf-8")
    assert "./libron_ui_10_regular.h" in font_ids_sh and "./newsreader_ui_" not in font_ids_sh

    sdfs_cpp = (ROOT / "src/SdCardFontSystem.cpp").read_text(encoding="utf-8")
    assert "bindBuiltinUiFamily" in sdfs_cpp
    assert "isBuiltinUiFontName" in sdfs_cpp
    assert "setGlyphFallback" in sdfs_cpp

    sa_h = (ROOT / "src/activities/settings/SettingsActivity.h").read_text(encoding="utf-8")
    sa_cpp = (ROOT / "src/activities/settings/SettingsActivity.cpp").read_text(encoding="utf-8")
    assert "snprintf(defaultLabel, sizeof(defaultLabel), tr(STR_UI_FONT_DEFAULT_FORMAT), tr(STR_FONT_LIBRON));" in sa_cpp
    assert "CheckForUpdates" not in sa_h and "CheckForUpdates" not in sa_cpp
    assert "OtaUpdateActivity" not in sa_h and "OtaUpdateActivity" not in sa_cpp

    nm_h = (ROOT / "src/activities/network/NetworkModeSelectionActivity.h").read_text(encoding="utf-8")
    nm_cpp = (ROOT / "src/activities/network/NetworkModeSelectionActivity.cpp").read_text(encoding="utf-8")
    assert "OPDS_BROWSER" not in nm_h and "OPDS_BROWSER" not in nm_cpp

    rse_cpp = (ROOT / "src/readwise/ReadwiseSyncEngine.cpp").read_text(encoding="utf-8")
    rsq_h = (ROOT / "src/readwise/ReadwiseSessionQueue.h").read_text(encoding="utf-8")
    rsq_cpp = (ROOT / "src/readwise/ReadwiseSessionQueue.cpp").read_text(encoding="utf-8")
    epub_cpp = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text(encoding="utf-8")
    lib_h = (ROOT / "src/activities/library/LibraryListActivity.h").read_text(encoding="utf-8")
    lib_cpp = (ROOT / "src/activities/library/LibraryListActivity.cpp").read_text(encoding="utf-8")
    rc_cpp = (ROOT / "src/readwise/ReadwiseClient.cpp").read_text(encoding="utf-8")
    assert "uploadAllPendingHighlights" in rse_cpp
    assert "notePendingHighlightBook" in rsq_cpp and "notePendingHighlightBook" in epub_cpp
    assert "renamePendingHighlightBook" in epub_cpp
    assert "renamePendingHighlightBook" in (ROOT / "src/activities/home/FileBrowserActivity.cpp").read_text(encoding="utf-8")
    assert "renamePendingHighlightBook" in (ROOT / "src/network/CrossPointWebServer.cpp").read_text(encoding="utf-8")
    assert "renamePendingHighlightBook" in (ROOT / "src/network/WebDAVHandler.cpp").read_text(encoding="utf-8")
    assert "removePendingHighlightBooks" in (ROOT / "src/util/BookCacheUtils.cpp").read_text(encoding="utf-8")
    assert "ReadingShelf" in rsq_h and "stripLeadingArticle" in rsq_cpp
    assert "sortCloudBooks" in rsq_cpp and "sortCloudBooks" in rc_cpp and "sortCloudBooks" in lib_cpp
    assert "STR_CLOUD_SECTION_READING" in lib_cpp
    assert "!isCloudTab() && !groupsCollapsed" in lib_h
    assert "!isCloudTab() && isRecentSort" in lib_cpp
    assert "EpubReaderUtils::applyRemoteProgressRatio" in lib_cpp
    assert "ensureBuffer" in rc_cpp and "cache && cap > 0" in rc_cpp
    assert "STR_READWISE_DRM_UNAVAILABLE" in rc_cpp


if __name__ == "__main__":
    check_settings_defaults()
    check_timezone_table_parity()
    check_device_info_coverage()
    check_branding_clean()
    check_lockscreen_sync_top_center_overlay()
    check_security_and_boot_and_logo()
    check_fonts_cloud_and_settings()
    print("Readwise Ink regression checks passed")
