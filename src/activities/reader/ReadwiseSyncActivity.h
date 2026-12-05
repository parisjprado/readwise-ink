#pragma once

#include <string>

#include "activities/Activity.h"
#include "components/UITheme.h"
#include "readwise/ReadwiseSyncEngine.h"

// In-reader two-way Readwise Books sync: uploads pending reading sessions &
// highlights, updates Reader EPUB progress, and checks whether Readwise Books
// has a newer reading position from another device.
class ReadwiseSyncActivity final : public Activity {
 public:
  ReadwiseSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string epubPath, std::string title,
                       std::string author, std::string isbn, float localProgress);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  enum class State {
    NOT_CONFIGURED,
    CONNECTING_WIFI,
    SYNCING,
    OFFER_JUMP,
    COMPLETE,
    ERROR,
  };

  std::string epubPath;
  std::string title;
  std::string author;
  std::string isbn;
  float localProgress = 0.0f;

  State state = State::SYNCING;
  readwise::BookSyncResult syncResult;
  std::string statusMessage;
  int selectedChoice = 0;  // 0 = Jump to Readwise, 1 = Keep Local
  unsigned long autoReturnAt = 0;
  bool wifiUsed = false;
  Rect jumpBtnRect{0, 0, 0, 0};
  Rect keepBtnRect{0, 0, 0, 0};

  void performSync();
  void applyRemoteProgressAndReturn();
  void returnToReader();
};
