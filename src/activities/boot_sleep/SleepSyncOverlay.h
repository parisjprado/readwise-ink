#pragma once

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalMemory.h>
#include <HalStorage.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include "fontIds.h"

#if FREEINK_DEVICE_METALIO_EINK4
constexpr auto kSleepCleanRefresh = HalDisplay::FULL_REFRESH;
#else
constexpr auto kSleepCleanRefresh = HalDisplay::HALF_REFRESH;
#endif

struct SleepPillBounds {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;

  bool valid() const { return w > 0 && h > 0; }
};

inline SleepPillBounds drawTopCenterSleepStatusPill(GfxRenderer& renderer, const char* text) {
  int mTop = 0;
  int mRight = 0;
  int mBottom = 0;
  int mLeft = 0;
  renderer.getOrientedViewableTRBL(&mTop, &mRight, &mBottom, &mLeft);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();

  constexpr int padX = 20;
  constexpr int padY = 9;
  constexpr int outerPad = 3;
  constexpr int radius = 10;
  constexpr int topGap = 14;
  const int fontId = UI_10_FONT_ID;

  const int maxTextW = std::max(40, screenW - mLeft - mRight - 2 * (padX + outerPad + 12));
  const std::string label = renderer.truncatedText(fontId, text ? text : "", maxTextW, EpdFontFamily::BOLD);
  const int textW = renderer.getTextWidth(fontId, label.c_str(), EpdFontFamily::BOLD);
  const int textH = renderer.getLineHeight(fontId);

  const int pillW = textW + 2 * padX;
  const int pillH = textH + 2 * padY;
  const int usableX = mLeft;
  const int usableW = std::max(pillW + 2 * outerPad, screenW - mLeft - mRight);
  const int pillX = usableX + (usableW - pillW) / 2;
  const int pillY = std::min(mTop + topGap, std::max(mTop + outerPad, screenH - mBottom - pillH - outerPad));

  // Crisp white halo separates the dark pill cleanly from dark cover artwork.
  renderer.fillRoundedRect(pillX - outerPad, pillY - outerPad, pillW + 2 * outerPad, pillH + 2 * outerPad,
                           radius + outerPad, Color::White);
  renderer.fillRoundedRect(pillX, pillY, pillW, pillH, radius, Color::Black);
  renderer.drawText(fontId, pillX + padX, pillY + padY, label.c_str(), false, EpdFontFamily::BOLD);

  const int outX = std::max(0, pillX - outerPad);
  const int outY = std::max(0, pillY - outerPad);
  const int outW = std::min(screenW - outX, (pillX + pillW + outerPad) - outX);
  const int outH = std::min(screenH - outY, (pillY + pillH + outerPad) - outY);
  return {outX, outY, outW, outH};
}

inline void clearPillFromOverlayGrayPlane(const GfxRenderer& renderer, const SleepPillBounds& bounds) {
  if (!bounds.valid()) return;
  // In non-absolute Overlay mode, 0 bits skip gray LUT nudging so the B/W pill remains sharp.
  renderer.fillRect(bounds.x, bounds.y, bounds.w, bounds.h, true);
}

struct SleepSyncCapture {
  const char* initialStatus = nullptr;
  bool captured = false;
  bool initialPillDrawn = false;
  bool isAbsoluteGray = false;
  bool isOverlayGray = false;
  bool isQuickResume = false;
  bool useFastQuickResume = false;
  HalDisplay::GrayscaleMode grayMode = HalDisplay::GrayscaleMode::Overlay;
  GfxRenderer::Orientation orientation = GfxRenderer::Orientation::Portrait;
  SleepPillBounds pillBounds{};

  size_t planeSize = 0;
  HalMemory::PsramBuffer plane0Psram;
  HalMemory::PsramBuffer plane1Psram;
  bool plane0OnSd = false;
  bool plane1OnSd = false;

  static constexpr const char* kPlane0File = "/.crosspoint/sleep_plane0.bin";
  static constexpr const char* kPlane1File = "/.crosspoint/sleep_plane1.bin";

  SleepSyncCapture() = default;
  SleepSyncCapture(const SleepSyncCapture&) = delete;
  SleepSyncCapture& operator=(const SleepSyncCapture&) = delete;
  ~SleepSyncCapture() { cleanup(); }

  bool captureBw(const GfxRenderer& renderer, const GfxRenderer::Orientation orient, const bool quickResume,
                 const bool fastQuickResume, const bool overlayGray = false) {
    captured = false;
    isAbsoluteGray = false;
    isOverlayGray = overlayGray;
    isQuickResume = quickResume;
    useFastQuickResume = fastQuickResume;
    orientation = orient;
    if (!savePlane(0, renderer)) return false;
    captured = true;
    return true;
  }

  bool captureLsb(const GfxRenderer& renderer, const HalDisplay::GrayscaleMode mode,
                  const GfxRenderer::Orientation orient) {
    captured = false;
    isAbsoluteGray = true;
    isOverlayGray = false;
    isQuickResume = false;
    useFastQuickResume = false;
    grayMode = mode;
    orientation = orient;
    return savePlane(0, renderer);
  }

  bool captureMsb(const GfxRenderer& renderer) {
    if (!isAbsoluteGray || !hasPlane(0)) return false;
    if (!savePlane(1, renderer)) {
      resetPlanes();
      return false;
    }
    captured = true;
    return true;
  }

  bool hasPlane(const int index) const {
    if (index == 0) return static_cast<bool>(plane0Psram) || plane0OnSd;
    if (index == 1) return static_cast<bool>(plane1Psram) || plane1OnSd;
    return false;
  }

  bool loadPlane(const int index, GfxRenderer& renderer) const {
    uint8_t* fb = renderer.getFrameBuffer();
    const size_t sz = renderer.getBufferSize();
    if (!fb || sz == 0 || sz != planeSize) return false;
    const auto& psram = (index == 0) ? plane0Psram : plane1Psram;
    if (psram) {
      memcpy(fb, psram.get(), sz);
      return true;
    }
    const bool onSd = (index == 0) ? plane0OnSd : plane1OnSd;
    if (!onSd) return false;
    const char* path = (index == 0) ? kPlane0File : kPlane1File;
    HalFile file;
    if (!Storage.openFileForRead("SLP", path, file)) return false;
    const size_t bytesRead = file.read(fb, sz);
    file.close();
    return bytesRead == sz;
  }

  void resetPlanes() {
    plane0Psram.reset();
    plane1Psram.reset();
    if (plane0OnSd) {
      Storage.remove(kPlane0File);
      plane0OnSd = false;
    }
    if (plane1OnSd) {
      Storage.remove(kPlane1File);
      plane1OnSd = false;
    }
    planeSize = 0;
    captured = false;
    isAbsoluteGray = false;
    isOverlayGray = false;
    isQuickResume = false;
    useFastQuickResume = false;
    pillBounds = {};
  }

  void cleanup() {
    resetPlanes();
    initialPillDrawn = false;
  }

 private:
  bool savePlane(const int index, const GfxRenderer& renderer) {
    const uint8_t* fb = renderer.getFrameBuffer();
    const size_t sz = renderer.getBufferSize();
    if (!fb || sz == 0) return false;
    planeSize = sz;

    auto& psram = (index == 0) ? plane0Psram : plane1Psram;
    bool& onSd = (index == 0) ? plane0OnSd : plane1OnSd;
    const char* path = (index == 0) ? kPlane0File : kPlane1File;

    if (!psram) {
      psram = HalMemory::allocatePsram(sz);
    }
    if (psram) {
      memcpy(psram.get(), fb, sz);
      onSd = false;
      return true;
    }

    HalFile file;
    if (!Storage.openFileForWrite("SLP", path, file)) return false;
    const size_t written = file.write(fb, sz);
    file.close();
    if (written != sz) {
      Storage.remove(path);
      onSd = false;
      return false;
    }
    onSd = true;
    return true;
  }
};
