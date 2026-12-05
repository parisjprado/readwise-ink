#pragma once

#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"

// Lets the user customize short press and long press functions for every
// physical button present on their device (Power, Side Up/Down, and Front
// Back/Confirm/Left/Right on button-only boards).
class ButtonCustomizationActivity final : public UiListActivity {
 public:
  ButtonCustomizationActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;

 protected:
  int listCount() const override;
  const char* headerTitle() const override;
  bool handleCustomInput() override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void render(RenderLock&& lock) override;

 private:
  struct Entry {
    StrId labelId = StrId::STR_DEFAULT_VALUE;
    bool isPowerShort = false;
    bool isPowerLong = false;
    bool isReset = false;
    uint8_t CrossPointSettings::* field = nullptr;
  };

  void buildEntries();
  const char* labelForShortPower(uint8_t val) const;
  const char* labelForButtonAction(uint8_t val) const;

  std::vector<Entry> entries;
  std::vector<freeink::ui::ListItem> rowItems_;
  std::vector<std::string> rowValues_;
  OptionPopup optionPopup;
};
