#pragma once

#include <string>

#include "activities/Activity.h"
#include "components/UITheme.h"
#include "readwise/ReadwiseSyncEngine.h"

// In-reader two-way Readwise sync: uploads pending reading sessions & highlights, then
// reconciles reading position. Auto mode pushes or pulls whichever side is further ahead;
// Manual mode (or a forced prompt) asks the user to push or pull when positions differ.
class ReadwiseSyncActivity final : public Activity {
 public:
  ReadwiseSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string epubPath, std::string title,
                       std::string author, std::string isbn, float localProgress, bool forcePrompt);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  enum class State {
    NOT_CONFIGURED,
    CONNECTING_WIFI,
    SYNCING,
    CHOOSE,
    COMPLETE,
    ERROR,
  };

  std::string epubPath;
  std::string title;
  std::string author;
  std::string isbn;
  float localProgress = 0.0f;
  bool forcePrompt = false;

  State state = State::SYNCING;
  readwise::BookSyncResult syncResult;
  std::string statusMessage;
  int selectedChoice = 0;  // 0 = Pull (jump to Readwise), 1 = Push (send this device's position)
  unsigned long autoReturnAt = 0;
  bool wifiUsed = false;
  Rect jumpBtnRect{0, 0, 0, 0};
  Rect pushBtnRect{0, 0, 0, 0};

  void performSync();
  void pullRemoteProgress();
  void pushLocalProgress();
  void returnToReader();
};
