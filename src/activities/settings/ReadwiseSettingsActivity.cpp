#include "ReadwiseSettingsActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>

#include <memory>

#include "MappedInputManager.h"
#include "ReadwiseQrLoginActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "readwise/ReadwiseClient.h"
#include "readwise/ReadwiseCredentialStore.h"
#include "readwise/ReadwiseSyncEngine.h"

namespace fui = freeink::ui;

namespace {
constexpr int IDX_STATUS = 0;
constexpr int IDX_ENTER_TOKEN = 1;
constexpr int IDX_QR_LOGIN = 2;
constexpr int IDX_SYNC_ON_SLEEP = 3;
constexpr int IDX_PUBLISH_FEED = 4;
constexpr int IDX_SYNC_HIGHLIGHTS = 5;
constexpr int IDX_PROGRESS_SYNC = 6;
constexpr int IDX_SYNC_NOW = 7;
constexpr int IDX_SIGN_OUT = 8;
}  // namespace

ReadwiseSettingsActivity::ReadwiseSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ReadwiseSettings", renderer, mappedInput) {
  rebuildRows();
}

void ReadwiseSettingsActivity::onEnter() {
  UiListActivity::onEnter();
  rebuildRows();
}

void ReadwiseSettingsActivity::rebuildRows() {
  const bool signedIn = READWISE_STORE.hasToken();
  itemCount = signedIn ? 9 : 8;

  rowItems_[IDX_STATUS].label = tr(STR_READWISE_STATUS);
  rowItems_[IDX_ENTER_TOKEN].label = tr(STR_READWISE_ENTER_TOKEN);
  rowItems_[IDX_QR_LOGIN].label = tr(STR_READWISE_QR_LOGIN);
  rowItems_[IDX_SYNC_ON_SLEEP].label = tr(STR_SYNC_ON_SLEEP);
  rowItems_[IDX_PUBLISH_FEED].label = tr(STR_READWISE_PUBLISH_FEED);
  rowItems_[IDX_SYNC_HIGHLIGHTS].label = tr(STR_READWISE_SYNC_HIGHLIGHTS);
  rowItems_[IDX_PROGRESS_SYNC].label = tr(STR_READWISE_PROGRESS_SYNC);
  rowItems_[IDX_SYNC_NOW].label = tr(STR_READWISE_SYNC_NOW);
  rowItems_[IDX_SIGN_OUT].label = tr(STR_READWISE_SIGN_OUT);

  for (int i = 0; i < MAX_ITEMS; ++i) {
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }
}

void ReadwiseSettingsActivity::onExit() {
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
  }
  UiListActivity::onExit();
}

int ReadwiseSettingsActivity::listCount() const { return itemCount; }

const char* ReadwiseSettingsActivity::headerTitle() const { return tr(STR_READWISE_LOGIN); }

void ReadwiseSettingsActivity::verifyTokenAndSave(const std::string& token) {
  if (token.empty()) return;

  if (WiFi.status() == WL_CONNECTED) {
    {
      RenderLock lock(*this);
      GUI.drawPopup(renderer, tr(STR_READWISE_VALIDATING));
      if (auto* fcm = renderer.getFontCacheManager()) {
        fcm->releaseSdFontCaches();
      }
    }
    bool booksAccess = false;
    std::string err;
    bool valid = false;
    {
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
      RenderLock lock(*this);
      GfxRenderer::FrameBufferLoan loan(renderer);
#endif
      readwise::ReadwiseClient client;
      valid = client.validateToken(token, booksAccess, err);
    }
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
    // Restore clean UI framebuffer after buildscratch reused it during TLS.
    requestUpdateAndWait();
#endif
    if (!valid) {
      {
        RenderLock lock(*this);
        GUI.drawPopup(renderer, err.empty() ? tr(STR_READWISE_INVALID_TOKEN) : err.c_str());
      }
      delay(1500);
      requestUpdate(true);
      return;
    }
  }

  READWISE_STORE.setToken(token);
  READWISE_STORE.saveToFile();
  rebuildRows();
  requestUpdateAndWait();
  {
    RenderLock lock(*this);
    GUI.drawPopup(renderer, tr(STR_READWISE_CONNECTED));
  }
  delay(1000);
  requestUpdate(true);
}

void ReadwiseSettingsActivity::enterTokenManually() {
  startActivityForResult(
      std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_READWISE_ENTER_TOKEN),
                                              READWISE_STORE.getToken(), 128, InputType::Text),
      [this](const ActivityResult& result) {
        if (!result.isCancelled) {
          const auto& kb = std::get<KeyboardResult>(result.data);
          verifyTokenAndSave(kb.text);
        }
      });
}

void ReadwiseSettingsActivity::runManualSync() {
  if (!READWISE_STORE.hasToken()) {
    {
      RenderLock lock(*this);
      GUI.drawPopup(renderer, tr(STR_READWISE_NOT_SIGNED_IN));
    }
    delay(1200);
    requestUpdate(true);
    return;
  }

  auto doSync = [this]() {
    {
      RenderLock lock(*this);
      GUI.drawPopup(renderer, tr(STR_READWISE_SYNCING));
      if (auto* fcm = renderer.getFontCacheManager()) {
        fcm->releaseSdFontCaches();
      }
    }
    trustedtime::startSync();
    int uploaded = 0;
    readwise::SyncStatus st = readwise::SyncStatus::Failed;
    {
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
      RenderLock lock(*this);
      GfxRenderer::FrameBufferLoan loan(renderer);
#endif
      st = readwise::syncQueuedSessionsOnly(&uploaded);
      if (st == readwise::SyncStatus::Success) {
        readwise::ReadwiseClient client;
        std::vector<readwise::CloudBook> cloudBooks;
        std::string err;
        client.fetchCloudBooks(cloudBooks, err);
      }
    }
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
    requestUpdateAndWait();
#endif
    {
      RenderLock lock(*this);
      GUI.drawPopup(renderer,
                    st == readwise::SyncStatus::Success ? tr(STR_READWISE_SYNCED) : tr(STR_READWISE_SYNC_FAILED));
    }
    delay(1200);
    requestUpdate(true);
  };

  if (WiFi.status() == WL_CONNECTED) {
    doSync();
    return;
  }

  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, false),
                         [this, doSync](const ActivityResult& result) {
                           if (!result.isCancelled && WiFi.status() == WL_CONNECTED) {
                             doSync();
                           } else {
                             requestUpdate(true);
                           }
                         });
}

void ReadwiseSettingsActivity::activateIndex(const int index) {
  app.clearTapFlash();
  switch (index) {
    case IDX_STATUS:
      break;
    case IDX_ENTER_TOKEN:
      enterTokenManually();
      break;
    case IDX_QR_LOGIN:
      startActivityForResult(std::make_unique<ReadwiseQrLoginActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) {
                               rebuildRows();
                               requestUpdate(true);
                             });
      break;
    case IDX_SYNC_ON_SLEEP:
      READWISE_STORE.setSyncOnSleep(!READWISE_STORE.getSyncOnSleep());
      READWISE_STORE.saveToFile();
      requestUpdate();
      break;
    case IDX_PUBLISH_FEED:
      READWISE_STORE.setPublishToFeed(!READWISE_STORE.getPublishToFeed());
      READWISE_STORE.saveToFile();
      requestUpdate();
      break;
    case IDX_SYNC_HIGHLIGHTS:
      READWISE_STORE.setSyncHighlights(!READWISE_STORE.getSyncHighlights());
      READWISE_STORE.saveToFile();
      requestUpdate();
      break;
    case IDX_PROGRESS_SYNC:
      READWISE_STORE.setProgressSyncMode(READWISE_STORE.isProgressSyncManual()
                                             ? ReadwiseCredentialStore::PROGRESS_SYNC_AUTO
                                             : ReadwiseCredentialStore::PROGRESS_SYNC_MANUAL);
      READWISE_STORE.saveToFile();
      requestUpdate();
      break;
    case IDX_SYNC_NOW:
      runManualSync();
      break;
    case IDX_SIGN_OUT:
      if (READWISE_STORE.hasToken()) {
        READWISE_STORE.clearToken();
        READWISE_STORE.saveToFile();
        rebuildRows();
        if (nav.selected >= itemCount) nav.reset(itemCount - 1);
        requestUpdate(true);
      }
      break;
  }
}

void ReadwiseSettingsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  rebuildRows();

  rowValues_[IDX_STATUS] =
      READWISE_STORE.hasToken() ? (std::string(tr(STR_READWISE_CONNECTED)) + " " + READWISE_STORE.getMaskedToken())
                                : tr(STR_READWISE_NOT_SIGNED_IN);
  rowValues_[IDX_ENTER_TOKEN].clear();
  rowValues_[IDX_QR_LOGIN].clear();
  rowValues_[IDX_SYNC_ON_SLEEP].clear();
  rowValues_[IDX_PUBLISH_FEED].clear();
  rowValues_[IDX_SYNC_HIGHLIGHTS].clear();
  rowValues_[IDX_PROGRESS_SYNC] =
      READWISE_STORE.isProgressSyncManual() ? tr(STR_READWISE_PROGRESS_MANUAL) : tr(STR_READWISE_PROGRESS_AUTO);
  rowValues_[IDX_SYNC_NOW].clear();
  rowValues_[IDX_SIGN_OUT].clear();

  for (int i = 0; i < itemCount; ++i) {
    rowItems_[i].value = rowValues_[i].empty() ? nullptr : rowValues_[i].c_str();
  }
  GUI.setCheckboxRow(rowItems_[IDX_SYNC_ON_SLEEP], READWISE_STORE.getSyncOnSleep());
  GUI.setCheckboxRow(rowItems_[IDX_PUBLISH_FEED], READWISE_STORE.getPublishToFeed());
  GUI.setCheckboxRow(rowItems_[IDX_SYNC_HIGHLIGHTS], READWISE_STORE.getSyncHighlights());

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(itemCount);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = 8;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}
