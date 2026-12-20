#include "ReadwiseSyncActivity.h"

#include <BoardConfig.h>
#include <Epub.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "CrossPointState.h"
#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "activities/ActivityManager.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/reader/EpubReaderUtils.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "readwise/ReadwiseCredentialStore.h"

namespace {
constexpr unsigned long AUTO_RETURN_MS = 1600;

bool pointInRect(const int x, const int y, const Rect& r) {
  return r.width > 0 && r.height > 0 && x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}
}  // namespace

ReadwiseSyncActivity::ReadwiseSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string epubPath,
                                           std::string title, std::string author, std::string isbn,
                                           const float localProgress, const bool forcePrompt)
    : Activity("ReadwiseSync", renderer, mappedInput),
      epubPath(std::move(epubPath)),
      title(std::move(title)),
      author(std::move(author)),
      isbn(std::move(isbn)),
      localProgress(std::clamp(localProgress, 0.0f, 1.0f)),
      forcePrompt(forcePrompt) {}

void ReadwiseSyncActivity::onEnter() {
  Activity::onEnter();

  if (!READWISE_STORE.hasToken()) {
    {
      RenderLock lock(*this);
      state = State::NOT_CONFIGURED;
      statusMessage = tr(STR_READWISE_NOT_SIGNED_IN);
    }
    requestUpdate(true);
    return;
  }

  if (WiFi.status() == WL_CONNECTED) {
    wifiUsed = true;
    performSync();
    return;
  }

  {
    RenderLock lock(*this);
    state = State::CONNECTING_WIFI;
  }
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, false),
                         [this](const ActivityResult& result) {
                           if (!result.isCancelled && WiFi.status() == WL_CONNECTED) {
                             wifiUsed = true;
                             trustedtime::startSync();
                             performSync();
                           } else {
                             returnToReader();
                           }
                         });
}

void ReadwiseSyncActivity::onExit() {
  if (wifiUsed && WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
  }
  Activity::onExit();
}

void ReadwiseSyncActivity::performSync() {
  {
    RenderLock lock(*this);
    state = State::SYNCING;
    statusMessage = tr(STR_READWISE_SYNCING);
  }
  requestUpdateAndWait();

  readwise::BookSyncResult res;
  {
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
    RenderLock lock(*this);
    GfxRenderer::FrameBufferLoan loan(renderer);
#endif
    res = readwise::syncBook(epubPath, title, author, isbn, localProgress, forcePrompt);
  }

  bool needWaitForChoose = false;
  {
    RenderLock lock(*this);
    syncResult = std::move(res);
    if (syncResult.status != readwise::SyncStatus::Success) {
      state = State::ERROR;
      statusMessage = tr(STR_READWISE_SYNC_FAILED);
    } else if (syncResult.progressOutcome == readwise::ProgressOutcome::Choose) {
      state = State::CHOOSE;
      // Default to the side that is further ahead; the user can switch.
      selectedChoice = syncResult.remoteProgress > localProgress ? 0 : 1;
      needWaitForChoose = true;
    } else if (syncResult.progressOutcome != readwise::ProgressOutcome::Pull) {
      state = State::COMPLETE;
      statusMessage = tr(STR_READWISE_SYNCED);
      autoReturnAt = millis() + AUTO_RETURN_MS;
    }
  }
  if (syncResult.status == readwise::SyncStatus::Success &&
      syncResult.progressOutcome == readwise::ProgressOutcome::Pull) {
    pullRemoteProgress();
    return;
  }
  if (needWaitForChoose) {
    requestUpdateAndWait();
  } else {
    requestUpdate(true);
  }
}

void ReadwiseSyncActivity::pullRemoteProgress() {
  {
    RenderLock lock(*this);
    state = State::SYNCING;
    statusMessage = tr(STR_READWISE_SYNCING);
  }
  requestUpdateAndWait();

  // No further network calls run for a pull: drop Wi-Fi STA DRAM (~40-50 KB on C3)
  // before taking FrameBufferLoan and loading the EPUB cache. Keep wifiUsed = true
  // so returnToReader() still performs its C3 silent restart.
  if (wifiUsed && WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
  }

  const float targetProgress = std::max(0.0f, syncResult.remoteProgress);
  float landed = localProgress;
  bool applied = false;
  {
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
    RenderLock lock(*this);
    GfxRenderer::FrameBufferLoan loan(renderer);
#endif
    applied = EpubReaderUtils::applyRemoteProgressRatio(epubPath, targetProgress, /*buildIfMissing=*/false, &landed);
  }
  {
    RenderLock lock(*this);
    if (applied) {
      readwise::notePulledProgress(epubPath, targetProgress, landed);
      char message[64];
      snprintf(message, sizeof(message), tr(STR_READWISE_JUMPED_PCT),
               static_cast<int>(std::round(targetProgress * 100.0f)));
      state = State::COMPLETE;
      statusMessage = message;
      autoReturnAt = millis() + AUTO_RETURN_MS;
    } else {
      state = State::ERROR;
      statusMessage = tr(STR_READWISE_SYNC_FAILED);
    }
  }
  requestUpdate(true);
}

void ReadwiseSyncActivity::pushLocalProgress() {
  {
    RenderLock lock(*this);
    state = State::SYNCING;
    statusMessage = tr(STR_READWISE_SYNCING);
  }
  requestUpdateAndWait();

  bool pushed = false;
  int extraSessions = 0;
  {
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
    RenderLock lock(*this);
    GfxRenderer::FrameBufferLoan loan(renderer);
#endif
    pushed = readwise::pushChosenProgress(epubPath, localProgress, syncResult.remoteBaseline, &extraSessions);
  }

  {
    RenderLock lock(*this);
    syncResult.sessionsUploaded += extraSessions;
    state = pushed ? State::COMPLETE : State::ERROR;
    statusMessage = pushed ? tr(STR_READWISE_SYNCED) : tr(STR_READWISE_SYNC_FAILED);
    if (pushed) autoReturnAt = millis() + AUTO_RETURN_MS;
  }
  requestUpdate(true);
}

void ReadwiseSyncActivity::returnToReader() {
  if (wifiUsed && WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
  }
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
  if (wifiUsed && !BoardConfig::hasTouch()) {
    // Reclaim fragmented Wi-Fi/TLS heap before reopening the reader on 380 KB C3.
    APP_STATE.openEpubPath = epubPath;
    APP_STATE.saveToFile();
    silentRestartToReader();
    return;
  }
#endif
  activityManager.goToReader(epubPath);
}

void ReadwiseSyncActivity::loop() {
  if (autoReturnAt > 0 && millis() >= autoReturnAt) {
    returnToReader();
    return;
  }

  if (state == State::CHOOSE) {
    int tapX = 0, tapY = 0;
    if (mappedInput.wasScreenTapped(tapX, tapY)) {
      if (pointInRect(tapX, tapY, jumpBtnRect)) {
        pullRemoteProgress();
        return;
      }
      if (pointInRect(tapX, tapY, pushBtnRect)) {
        pushLocalProgress();
        return;
      }
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::NavPrevious) ||
        mappedInput.wasReleased(MappedInputManager::Button::NavNext)) {
      selectedChoice = 1 - selectedChoice;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (selectedChoice == 0) {
        pullRemoteProgress();
      } else {
        pushLocalProgress();
      }
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasBackGesture()) {
      returnToReader();
      return;
    }
    return;
  }

  if (state == State::NOT_CONFIGURED || state == State::ERROR || state == State::COMPLETE) {
    int tapX = 0, tapY = 0;
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasBackGesture() ||
        mappedInput.wasScreenTapped(tapX, tapY)) {
      returnToReader();
    }
  }
}

void ReadwiseSyncActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const Rect content = UITheme::getContentArea(renderer);

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_READWISE_SYNC));

  const int centerY = content.y + content.height / 2 - 40;
  if (state == State::CHOOSE) {
    char remoteLine[64];
    char localLine[64];
    const int remotePct = syncResult.remoteProgress >= 0.0f
                              ? static_cast<int>(std::round(syncResult.remoteProgress * 100.0f))
                              : 0;
    snprintf(remoteLine, sizeof(remoteLine), tr(STR_READWISE_REMOTE_PCT), remotePct);
    snprintf(localLine, sizeof(localLine), tr(STR_READWISE_LOCAL_PCT),
             static_cast<int>(std::round(localProgress * 100.0f)));

    renderer.drawCenteredText(UI_12_FONT_ID, centerY - 30, tr(STR_READWISE_CHOOSE_POSITION), true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, centerY + 6, remoteLine);
    renderer.drawCenteredText(SMALL_FONT_ID, centerY + 32, localLine);

    const int btnY = centerY + 68;
    const int btnH = 44;
    const int btnW = std::max(120, content.width - 32);
    const int btnX = content.x + (content.width - btnW) / 2;

    jumpBtnRect = Rect{btnX, btnY, btnW, btnH};
    renderer.fillRect(btnX, btnY, btnW, btnH, selectedChoice == 0);
    renderer.drawRect(btnX, btnY, btnW, btnH, true);
    renderer.drawCenteredText(UI_10_FONT_ID, btnY + 12, tr(STR_READWISE_JUMP_POS), selectedChoice != 0,
                              EpdFontFamily::BOLD);

    const int btn2Y = btnY + btnH + 14;
    pushBtnRect = Rect{btnX, btn2Y, btnW, btnH};
    renderer.fillRect(btnX, btn2Y, btnW, btnH, selectedChoice == 1);
    renderer.drawRect(btnX, btn2Y, btnW, btnH, true);
    renderer.drawCenteredText(UI_10_FONT_ID, btn2Y + 12, tr(STR_READWISE_PUSH_POS), selectedChoice != 1,
                              EpdFontFamily::BOLD);

    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else {
    jumpBtnRect = Rect{0, 0, 0, 0};
    pushBtnRect = Rect{0, 0, 0, 0};
    renderer.drawCenteredText(UI_12_FONT_ID, centerY, statusMessage.c_str(), true, EpdFontFamily::BOLD);
    if (state == State::COMPLETE && (syncResult.sessionsUploaded > 0 || syncResult.highlightsUploaded > 0)) {
      char details[80];
      snprintf(details, sizeof(details), tr(STR_READWISE_SYNC_SUMMARY), syncResult.sessionsUploaded,
               syncResult.highlightsUploaded);
      renderer.drawCenteredText(SMALL_FONT_ID, centerY + 36, details);
    } else if (state == State::NOT_CONFIGURED) {
      renderer.drawCenteredText(SMALL_FONT_ID, centerY + 36, tr(STR_READWISE_SETUP_PATH));
    }
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }

  renderer.displayBuffer();
}
