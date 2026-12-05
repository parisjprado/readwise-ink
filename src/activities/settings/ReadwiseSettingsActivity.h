#pragma once

#include <array>
#include <string>

#include "activities/UiListActivity.h"

// Readwise Login & Sync settings screen (replaces KOReader / CrossPoint Sync).
class ReadwiseSettingsActivity final : public UiListActivity {
 public:
  static constexpr int MAX_ITEMS = 8;

  ReadwiseSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;

 protected:
  int listCount() const override;
  const char* headerTitle() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;

 private:
  void rebuildRows();
  void enterTokenManually();
  void runManualSync();
  void verifyTokenAndSave(const std::string& token);

  int itemCount = 0;
  std::array<freeink::ui::ListItem, MAX_ITEMS> rowItems_{};
  std::array<std::string, MAX_ITEMS> rowValues_{};
};
