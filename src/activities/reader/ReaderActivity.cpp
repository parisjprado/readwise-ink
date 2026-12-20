#include "ReaderActivity.h"

#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <Memory.h>
#include <TrustedTime.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "EpubReaderActivity.h"
#include "ReaderUtils.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "XtcReaderActivity.h"
#include "activities/RenderLock.h"
#include "readwise/ReadwiseCredentialStore.h"
#include "readwise/ReadwiseSessionQueue.h"
#include "sync/ReadingSessionLog.h"
#include "util/PluginEvents.h"

ReaderActivity::ReaderActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput,
                               std::string bookPath, const bool allowFastInitialRefresh)
    : Activity(name, renderer, mappedInput), bookPath(std::move(bookPath)) {
  if (allowFastInitialRefresh) {
    const int refreshFrequency = SETTINGS.getRefreshFrequency();
    pagesUntilFullRefresh = refreshFrequency > 1 ? refreshFrequency : 2;
  }
}

std::unique_ptr<ReaderActivity> ReaderActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                       std::string path, const bool allowFastInitialRefresh) {
  // ActivityManager requires heap ownership; each branch allocates exactly one screen-lifetime object.
  std::unique_ptr<ReaderActivity> activity;
  if (FsHelpers::hasXtcExtension(path)) {
    activity = makeUniqueNoThrow<XtcReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
  } else {
    activity = makeUniqueNoThrow<EpubReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
  }

  if (!activity) {
    LOG_ERR("READER", "OOM: reader activity");
  }
  return activity;
}

void ReaderActivity::applyInitialOrientation() { ReaderUtils::applyOrientation(renderer, SETTINGS.orientation); }

void ReaderActivity::disableFastInitialRefresh() { pagesUntilFullRefresh = 0; }

void ReaderActivity::notePageTurn(const bool forward, const bool succeeded) {
  RenderLock lock(*this);
  readerSession.noteTurn(forward, succeeded);
  if (forward && succeeded) {
    rwSession.pendingForward = true;
  }
}

void ReaderActivity::onEnter() {
  Activity::onEnter();

  // Heap ledger for field crash reports: free vs largest block distinguishes a
  // leak (free falls) from fragmentation (free stable, largest collapses).
  LOG_INF("MEM", "reader enter: free=%u max_block=%u", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

  if (!Storage.exists(bookPath.c_str())) {
    LOG_ERR("READER", "File does not exist: %s", bookPath.c_str());
    finish();
    return;
  }

  // Clear remembered book after opening it
  if (!APP_STATE.openEpubPath.empty()) {
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
  }

  {
    RenderLock lock;
    sdFontSystem.ensureLoaded(renderer);
  }
  applyInitialOrientation();

  if (!loadBook()) {
    if (!handleLoadFailure()) finish();
    return;
  }

  requestUpdate();
}

void ReaderActivity::rememberBookOnceRendered() {
  if (bookRemembered || !pageRendered.load(std::memory_order_acquire)) return;
  bookRemembered = true;
  APP_STATE.openEpubPath = bookPath;
  APP_STATE.saveToFile();
  RECENT_BOOKS.addBook(bookPath, getBookTitle(), getBookAuthor(), getBookThumbBmpPath());
  const pluginevents::Var openVars[] = {{"book", bookPath.c_str()}};
  pluginevents::emit(pluginevents::Event::ReaderOpen, openVars, 1);
}

void ReaderActivity::onExit() {
  Activity::onExit();

  // The first page can finish rendering after the last reader loop.
  rememberBookOnceRendered();

  // Keep rebuildable font buffers from pinning the heap between reading sessions.
  if (auto* fontCache = renderer.getFontCacheManager()) {
    fontCache->releaseSdFontCaches();
  }

  LOG_INF("MEM", "reader exit: free=%u max_block=%u", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

  // Flush BEFORE the ReaderExit event: the session's final progress must be
  // durable before a subscriber can act on the exit notification.
  flushReaderSession();

  if (pluginevents::anySubscriber(pluginevents::Event::ReaderExit)) {
    const ScreenshotInfo info = getScreenshotInfo();
    char percent[8];
    char endPercent[8];
    snprintf(percent, sizeof(percent), "%d", info.progressPercent);
    snprintf(endPercent, sizeof(endPercent), "%d", info.endProgressPercent);
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()}, {"percent", percent}, {"end_percent", endPercent}};
    pluginevents::emit(pluginevents::Event::ReaderExit, vars, 3);
  }

  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  APP_STATE.readerActivityLoadCount = 0;
  APP_STATE.saveToFile();

  endOfBookOptions.reset();
  endOfBookOptionsReady.store(false, std::memory_order_release);
}

void ReaderActivity::ensureRwSidecarLoaded() {
  if (rwSidecarLoaded) return;
  rwSidecarLoaded = true;
  readwise::BookSidecar sidecar;
  if (readwise::loadBookSidecar(bookPath, sidecar)) {
    rwCachedBookId = sidecar.bookId;
    rwCachedReaderDocId = std::move(sidecar.readerDocId);
    rwCachedIsbn = std::move(sidecar.isbn);
  }
}

void ReaderActivity::flushRwCheckpointIfDue() {
  if (!rwCheckpointDue.exchange(false, std::memory_order_acq_rel)) return;

  ReadwiseSessionState snap;
  {
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) {
      rwCheckpointDue.store(true, std::memory_order_release);
      return;
    }
    snap = rwSession;
  }
  if (!snap.active || snap.activeSeconds < 10 || snap.endProgressBp <= snap.startProgressBp) return;

  ensureRwSidecarLoaded();
  const uint32_t nowMs = millis();
  const int64_t nowEpoch = trustedtime::trustedNow();
  const uint32_t wallSpanSec = (nowMs - snap.openedMs) / 1000;
  const uint32_t pausedSec = wallSpanSec > snap.activeSeconds ? (wallSpanSec - snap.activeSeconds) : 0;

  readwise::QueuedSession cp;
  cp.bookPath = bookPath;
  cp.bookId = rwCachedBookId;
  cp.readerDocId = rwCachedReaderDocId;
  cp.title = getBookTitle();
  cp.author = getBookAuthor();
  cp.isbn = rwCachedIsbn;
  cp.activeSeconds = snap.activeSeconds;
  cp.pausedSeconds = pausedSec;
  cp.startProgressBp = snap.startProgressBp;
  cp.endProgressBp = snap.endProgressBp;
  cp.timezone = readwise::currentIanaTimezone();
  cp.publishToFeed = READWISE_STORE.getPublishToFeed();
  if (nowEpoch > 1700000000) {
    const uint32_t span = std::max<uint32_t>(wallSpanSec, cp.activeSeconds);
    cp.endedAt = nowEpoch;
    cp.startedAt = nowEpoch - static_cast<int64_t>(span);
  }
  readwise::saveActiveSessionCheckpoint(cp);
}

void ReaderActivity::prepareForSleep() { flushReaderSession(); }

void ReaderActivity::flushReaderSession() {
  rwCheckpointDue.store(false, std::memory_order_release);
  // Finalize Readwise Books session (counts final page dwell up to 5 min and
  // works both with live RTC/NTP and offline before NTP sync). Only sessions that
  // actually advanced forward progress are recorded.
  if (rwSession.active) {
    const uint32_t nowMs = millis();
    const int64_t nowEpoch = trustedtime::trustedNow();
    const uint16_t curBp = static_cast<uint16_t>(std::clamp(getProgressBasisPoints(), 0, 10000));
    if (rwSession.pendingForward && curBp > rwSession.endProgressBp) {
      rwSession.endProgressBp = curBp;
    }

    const uint32_t finalDwellSec = (nowMs - rwSession.anchorMs) / 1000;
    if (finalDwellSec >= 2) {
      // Cap un-turned final page dwell at 5 minutes so leaving the reader open
      // on a table doesn't inflate reading time.
      rwSession.activeSeconds += std::min<uint32_t>(finalDwellSec, 300);
    }

    const uint32_t wallSpanSec = (nowMs - rwSession.openedMs) / 1000;
    const uint32_t pausedSec = wallSpanSec > rwSession.activeSeconds ? (wallSpanSec - rwSession.activeSeconds) : 0;

    if (rwSession.endProgressBp > rwSession.startProgressBp) {
      ensureRwSidecarLoaded();

      readwise::QueuedSession qs;
      qs.bookPath = bookPath;
      qs.bookId = rwCachedBookId;
      qs.readerDocId = rwCachedReaderDocId;
      qs.title = getBookTitle();
      qs.author = getBookAuthor();
      qs.isbn = rwCachedIsbn;
      qs.activeSeconds = std::max<uint32_t>(rwSession.activeSeconds, 5);
      qs.pausedSeconds = pausedSec;
      qs.startProgressBp = rwSession.startProgressBp;
      qs.endProgressBp = rwSession.endProgressBp;
      qs.timezone = readwise::currentIanaTimezone();
      qs.publishToFeed = READWISE_STORE.getPublishToFeed();

      // Anchor startedAt from endedAt using monotonic wallSpanSec so an SNTP
      // clock jump mid-session on RTC-less boards (X3/X4) never inflates duration.
      if (nowEpoch > 1700000000) {
        const uint32_t span = std::max<uint32_t>(wallSpanSec, qs.activeSeconds);
        qs.endedAt = nowEpoch;
        qs.startedAt = nowEpoch - static_cast<int64_t>(span);
      } else {
        // Offline before NTP sync: ReadwiseSyncEngine will anchor to trustedNow() once Wi-Fi connects.
        qs.startedAt = 0;
        qs.endedAt = 0;
      }
      readwise::enqueueSession(qs);
    }
    readwise::clearActiveSessionCheckpoint();
  }
  rwSession = {};

  if (!readerSession.isEmitWorthy()) {
    readerSession.reset();
    return;
  }

  // The history uses the id progress sync uses, so the server files a session under the same book.
  // Plugins always receive the binary id; hash the file only when one of the two needs it.
  const bool subscribed = pluginevents::anySubscriber(pluginevents::Event::ReaderSession);
  const bool binaryMatch = KOREADER_STORE.getMatchMethod() == DocumentMatchMethod::BINARY;
  const std::string document = (subscribed || binaryMatch) ? KOReaderDocumentId::calculate(bookPath) : std::string();
  readingSessionLog::append(binaryMatch ? document : KOReaderDocumentId::calculateFromFilename(bookPath), bookPath,
                            getBookTitle(), readerSession.startTime(), readerSession.durationSeconds(),
                            readerSession.startProgressBp(), readerSession.endProgressBp());

  const bool validDocument =
      document.size() == 32 && std::all_of(document.begin(), document.end(), [](const unsigned char c) {
        return std::isdigit(c) || (c >= 'a' && c <= 'f');
      });
  if (subscribed && validDocument) {
    char startTime[24];
    char endTime[24];
    char duration[16];
    char startProgress[8];
    char endProgress[8];
    snprintf(startTime, sizeof(startTime), "%lld", static_cast<long long>(readerSession.startTime()));
    snprintf(endTime, sizeof(endTime), "%lld", static_cast<long long>(readerSession.endTime()));
    snprintf(duration, sizeof(duration), "%lu", static_cast<unsigned long>(readerSession.durationSeconds()));
    snprintf(startProgress, sizeof(startProgress), "%u", readerSession.startProgressBp());
    snprintf(endProgress, sizeof(endProgress), "%u", readerSession.endProgressBp());
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()},       {"document", document.c_str()},
                                      {"start_time", startTime},        {"end_time", endTime},
                                      {"duration_seconds", duration},   {"start_progress_bp", startProgress},
                                      {"end_progress_bp", endProgress}, {"progress_scale", "10000"}};
    pluginevents::emit(pluginevents::Event::ReaderSession, vars, 8);
  }
  readerSession.reset();
}

bool ReaderActivity::handleBackNavigation() {
  return ReaderUtils::handleBackNavigation(mappedInput, activityManager, bookPath.c_str(),
                                           {this, [](void* ctx) { static_cast<ReaderActivity*>(ctx)->onGoHome(); }});
}

void ReaderActivity::clearEndOfBookOptionsIfNeeded() {
  if (isAtEndOfBook() || !endOfBookOptionsReady.load(std::memory_order_acquire)) return;

  RenderLock lock(*this);
  endOfBookOptionsReady.store(false, std::memory_order_release);
  endOfBookOptions.reset();
}

bool ReaderActivity::endOfBookMenuActive() const {
  return isAtEndOfBook() && endOfBookOptionsReady.load(std::memory_order_acquire) && endOfBookOptions->menuActive();
}

bool ReaderActivity::handleEndOfBookMenu(const bool suppressConfirmRelease) {
  if (suppressConfirmRelease || !endOfBookMenuActive()) {
    return false;
  }

  std::string openPath;
  switch (endOfBookOptions->handleMenuInput(mappedInput, &openPath)) {
    case EndOfBookOptions::Action::OpenBook:
      activityManager.goToReader(openPath);
      return true;
    case EndOfBookOptions::Action::GoHome:
      onGoHome();
      return true;
    case EndOfBookOptions::Action::LastPage:
      onReturnFromEndOfBook();
      requestUpdate();
      return true;
    case EndOfBookOptions::Action::Redraw:
      requestUpdate();
      return true;
    case EndOfBookOptions::Action::None:
      return false;
  }

  return false;
}

bool ReaderActivity::handleEndOfBookPageTurn(const bool prevTriggered, const bool nextTriggered) {
  if (!isAtEndOfBook()) return false;

  if (endOfBookOptionsReady.load(std::memory_order_acquire) && endOfBookOptions->menuActive()) {
    return true;
  }
  if (nextTriggered) {
    onGoHome();
  } else if (prevTriggered) {
    onReturnFromEndOfBook();
    requestUpdate();
  }
  return true;
}

void ReaderActivity::loop() {
  rememberBookOnceRendered();
  flushRwCheckpointIfDue();
  clearEndOfBookOptionsIfNeeded();
  if (handleEndOfBookMenu()) return;
  if (handleFormatInput()) return;
  if (handleBackNavigation()) return;

  const auto touch = ReaderUtils::detectTouchPageTurn(renderer, mappedInput);
  auto [prevTriggered, nextTriggered, fromTilt] = ReaderUtils::detectPageTurn(mappedInput);
  prevTriggered = prevTriggered || touch.prev;
  nextTriggered = nextTriggered || touch.next;
  if (!prevTriggered && !nextTriggered) return;
  if (handleEndOfBookPageTurn(prevTriggered, nextTriggered)) return;

  const unsigned long heldMs = (touch.prev || touch.next) ? touch.heldMs : mappedInput.getHeldTime();
  const bool skip =
      !fromTilt && SETTINGS.longPressButtonBehavior == SETTINGS.CHAPTER_SKIP && heldMs >= ReaderUtils::SKIP_HOLD_MS;

  const bool changed = skip ? skipPages(prevTriggered ? -10 : 10) : pageTurn(!prevTriggered);
  // A skip is navigation, not reading: it never counts toward session dwell.
  notePageTurn(!skip && !prevTriggered, changed);
  if (changed && (touch.prev || touch.next)) haptic_feedback::touchAction(skip);
  requestUpdate();
}

void ReaderActivity::render(RenderLock&&) {
  // Pure in-memory session update (zero SD/EPUB I/O or heap allocation on the
  // 8 KB C3 render stack). SD checkpoint writes happen asynchronously on loop().
  const auto updateRwSession = [this](const uint32_t nowMs, const int64_t /*nowEpoch*/, const int bpRaw) {
    const uint16_t bp = static_cast<uint16_t>(std::clamp(bpRaw, 0, 10000));
    if (rwOpenedBp < 0) rwOpenedBp = static_cast<int16_t>(bp);
    rwLastBp = static_cast<int16_t>(bp);
    if (!rwSession.hasAnchor) {
      rwSession.hasAnchor = true;
      rwSession.anchorMs = nowMs;
      rwSession.anchorProgressBp = bp;
      rwSession.pendingForward = false;
      return;
    }
    if (rwSession.pendingForward) {
      const uint32_t dwellSec = (nowMs - rwSession.anchorMs) / 1000;
      if (!rwSession.active) {
        rwSession.active = true;
        rwSession.openedMs = rwSession.anchorMs;
        rwSession.lastCheckpointMs = nowMs;
        rwSession.activeSeconds = 0;
        rwSession.startProgressBp = rwSession.anchorProgressBp;
        rwSession.endProgressBp = std::max(rwSession.anchorProgressBp, bp);
      }
      if (dwellSec >= 2) {
        // Cap single-page dwell at 15 min so walking away counts as paused time.
        rwSession.activeSeconds += std::min<uint32_t>(dwellSec, 900);
      }
      if (bp > rwSession.endProgressBp) rwSession.endProgressBp = bp;
    }
    rwSession.anchorMs = nowMs;
    rwSession.anchorProgressBp = bp;
    rwSession.pendingForward = false;

    constexpr uint32_t CHECKPOINT_INTERVAL_MS = 120000;
    if (rwSession.active && nowMs - rwSession.lastCheckpointMs >= CHECKPOINT_INTERVAL_MS &&
        rwSession.activeSeconds >= 10 && rwSession.endProgressBp > rwSession.startProgressBp) {
      rwSession.lastCheckpointMs = nowMs;
      rwCheckpointDue.store(true, std::memory_order_release);
    }
  };

  if (isAtEndOfBook()) {
    if (!endOfBookOptions) {
      endOfBookOptions = makeUniqueNoThrow<EndOfBookOptions>(renderer);
      if (!endOfBookOptions) LOG_ERR("READER", "OOM: EndOfBookOptions");
    }
    renderer.clearScreen();
    if (endOfBookOptions) {
      endOfBookOptions->loadOnce(bookPath);
      // Release-publish AFTER loadOnce() so the main task's acquire load can't
      // observe an object whose names/selector are still being populated.
      endOfBookOptionsReady.store(true, std::memory_order_release);
      endOfBookOptions->render(renderer, mappedInput);
    }
    renderer.displayBuffer();
    onEndOfBookRendered();
    markPageRendered();
    const uint32_t nowMs = millis();
    const int64_t nowEpoch = trustedtime::trustedNow();
    const int bp = getProgressBasisPoints();
    readerSession.onRenderComplete(nowMs, nowEpoch, bp);
    updateRwSession(nowMs, nowEpoch, bp);
    return;
  }

  renderBook();
  const uint32_t nowMs = millis();
  const int64_t nowEpoch = trustedtime::trustedNow();
  const int bp = getProgressBasisPoints();
  readerSession.onRenderComplete(nowMs, nowEpoch, bp);
  updateRwSession(nowMs, nowEpoch, bp);
}

bool ReaderActivity::handleForcedRefresh() {
  {
    RenderLock lock(*this);
    pagesUntilFullRefresh = 1;
    forcedRefreshPending = true;
  }
  requestUpdate();
  return true;
}
