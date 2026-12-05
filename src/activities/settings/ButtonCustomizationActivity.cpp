#include "ButtonCustomizationActivity.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalFrontlight.h>
#include <I18n.h>

#include <array>

#include "MappedInputManager.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

namespace {

struct ActionChoice {
  uint8_t value;
  StrId labelId;
};

constexpr ActionChoice kPowerShortChoices[] = {
    {CrossPointSettings::SLEEP, StrId::STR_SLEEP},
    {CrossPointSettings::IGNORE, StrId::STR_DISABLED},
    {CrossPointSettings::PAGE_TURN, StrId::STR_BTN_NEXT_PAGE},
    {CrossPointSettings::FORCE_REFRESH, StrId::STR_FORCE_REFRESH},
    {CrossPointSettings::PWR_READER_MENU, StrId::STR_READER_MENU},
    {CrossPointSettings::PWR_SYNC, StrId::STR_READWISE_SYNC},
    {CrossPointSettings::CREATE_CLIPPING, StrId::STR_BTN_HIGHLIGHT},
    {CrossPointSettings::PWR_BOOKMARK, StrId::STR_BOOKMARK_OPTION},
    {CrossPointSettings::FOOTNOTES, StrId::STR_FOOTNOTES},
    {CrossPointSettings::PWR_FRONTLIGHT, StrId::STR_TOGGLE_FRONTLIGHT},
};

constexpr ActionChoice kPowerLongChoices[] = {
    {CrossPointSettings::BTN_SLEEP, StrId::STR_SLEEP},
    {CrossPointSettings::BTN_FORCE_REFRESH, StrId::STR_FORCE_REFRESH},
    {CrossPointSettings::BTN_TOGGLE_FRONTLIGHT, StrId::STR_TOGGLE_FRONTLIGHT},
    {CrossPointSettings::BTN_TOGGLE_NIGHT_MODE, StrId::STR_NIGHT_MODE},
    {CrossPointSettings::BTN_DISABLED, StrId::STR_DISABLED},
};

constexpr ActionChoice kReaderButtonChoices[] = {
    {CrossPointSettings::BTN_DEFAULT, StrId::STR_DEFAULT_VALUE},
    {CrossPointSettings::BTN_NEXT_PAGE, StrId::STR_BTN_NEXT_PAGE},
    {CrossPointSettings::BTN_PREV_PAGE, StrId::STR_BTN_PREV_PAGE},
    {CrossPointSettings::BTN_NEXT_CHAPTER, StrId::STR_BT_NEXT_CHAPTER},
    {CrossPointSettings::BTN_PREV_CHAPTER, StrId::STR_BT_PREV_CHAPTER},
    {CrossPointSettings::BTN_SLEEP, StrId::STR_SLEEP},
    {CrossPointSettings::BTN_READER_MENU, StrId::STR_READER_MENU},
    {CrossPointSettings::BTN_SYNC_READWISE, StrId::STR_READWISE_SYNC},
    {CrossPointSettings::BTN_HIGHLIGHT, StrId::STR_BTN_HIGHLIGHT},
    {CrossPointSettings::BTN_BOOKMARK, StrId::STR_BOOKMARK_OPTION},
    {CrossPointSettings::BTN_DICTIONARY, StrId::STR_DICTIONARY},
    {CrossPointSettings::BTN_FOOTNOTES, StrId::STR_FOOTNOTES},
    {CrossPointSettings::BTN_FORCE_REFRESH, StrId::STR_FORCE_REFRESH},
    {CrossPointSettings::BTN_ROTATE_SCREEN, StrId::STR_BTN_ROTATE_SCREEN},
    {CrossPointSettings::BTN_TOGGLE_FRONTLIGHT, StrId::STR_TOGGLE_FRONTLIGHT},
    {CrossPointSettings::BTN_TOGGLE_NIGHT_MODE, StrId::STR_NIGHT_MODE},
    {CrossPointSettings::BTN_GO_HOME, StrId::STR_GO_HOME_BUTTON},
    {CrossPointSettings::BTN_DISABLED, StrId::STR_DISABLED},
};

}  // namespace

ButtonCustomizationActivity::ButtonCustomizationActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ButtonCustomization", renderer, mappedInput) {
  buildEntries();
}

void ButtonCustomizationActivity::onEnter() {
  UiListActivity::onEnter();
  buildEntries();
}

void ButtonCustomizationActivity::buildEntries() {
  entries.clear();
  entries.push_back({StrId::STR_BTN_POWER_SHORT, true, false, false, nullptr});
  entries.push_back({StrId::STR_BTN_POWER_LONG, false, true, false, &CrossPointSettings::longPwrBtn});
  entries.push_back({StrId::STR_BTN_UP_SHORT, false, false, false, &CrossPointSettings::btnUpShort});
  entries.push_back({StrId::STR_BTN_UP_LONG, false, false, false, &CrossPointSettings::btnUpLong});
  entries.push_back({StrId::STR_BTN_DOWN_SHORT, false, false, false, &CrossPointSettings::btnDownShort});
  entries.push_back({StrId::STR_BTN_DOWN_LONG, false, false, false, &CrossPointSettings::btnDownLong});

  if (!BoardConfig::hasTouch()) {
    entries.push_back({StrId::STR_BTN_BACK_SHORT, false, false, false, &CrossPointSettings::btnBackShort});
    entries.push_back({StrId::STR_BTN_BACK_LONG, false, false, false, &CrossPointSettings::btnBackLong});
    entries.push_back({StrId::STR_BTN_CONFIRM_SHORT, false, false, false, &CrossPointSettings::btnConfirmShort});
    entries.push_back({StrId::STR_BTN_CONFIRM_LONG, false, false, false, &CrossPointSettings::btnConfirmLong});
    entries.push_back({StrId::STR_BTN_LEFT_SHORT, false, false, false, &CrossPointSettings::btnLeftShort});
    entries.push_back({StrId::STR_BTN_LEFT_LONG, false, false, false, &CrossPointSettings::btnLeftLong});
    entries.push_back({StrId::STR_BTN_RIGHT_SHORT, false, false, false, &CrossPointSettings::btnRightShort});
    entries.push_back({StrId::STR_BTN_RIGHT_LONG, false, false, false, &CrossPointSettings::btnRightLong});
  }

  entries.push_back({StrId::STR_BTN_RESET_DEFAULTS, false, false, true, nullptr});

  rowValues_.assign(entries.size(), std::string());
  rowItems_.clear();
  rowItems_.reserve(entries.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    fui::ListItem item;
    item.label = I18N.get(entries[i].labelId);
    item.actionValue = static_cast<int16_t>(i);
    rowItems_.push_back(item);
  }
}

int ButtonCustomizationActivity::listCount() const { return static_cast<int>(entries.size()); }

const char* ButtonCustomizationActivity::headerTitle() const { return tr(STR_BUTTON_CUSTOMIZATION); }

bool ButtonCustomizationActivity::handleCustomInput() {
  return optionPopup.handleInput(mappedInput, [this] { requestUpdate(); });
}

const char* ButtonCustomizationActivity::labelForShortPower(const uint8_t val) const {
  for (const auto& c : kPowerShortChoices) {
    if (c.value == val) return I18N.get(c.labelId);
  }
  return tr(STR_DEFAULT_VALUE);
}

const char* ButtonCustomizationActivity::labelForButtonAction(const uint8_t val) const {
  for (const auto& c : kReaderButtonChoices) {
    if (c.value == val) return I18N.get(c.labelId);
  }
  return tr(STR_DEFAULT_VALUE);
}

void ButtonCustomizationActivity::activateIndex(const int index) {
  if (optionPopup.isActive()) return;
  if (index < 0 || index >= static_cast<int>(entries.size())) return;
  app.clearTapFlash();

  const Entry& entry = entries[static_cast<size_t>(index)];
  if (entry.isReset) {
    SETTINGS.shortPwrBtn = CrossPointSettings::SLEEP;
    SETTINGS.longPwrBtn = CrossPointSettings::BTN_SLEEP;
    SETTINGS.btnUpShort = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnUpLong = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnDownShort = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnDownLong = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnBackShort = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnBackLong = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnConfirmShort = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnConfirmLong = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnLeftShort = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnLeftLong = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnRightShort = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.btnRightLong = CrossPointSettings::BTN_DEFAULT;
    SETTINGS.saveToFile();
    requestUpdate(true);
    return;
  }

  std::vector<const char*> labels;
  std::vector<uint8_t> values;
  int currentIdx = 0;

  if (entry.isPowerShort) {
    for (const auto& c : kPowerShortChoices) {
      if (c.value == CrossPointSettings::PWR_FRONTLIGHT && !Frontlight.present()) continue;
      if (c.value == SETTINGS.shortPwrBtn) currentIdx = static_cast<int>(values.size());
      labels.push_back(I18N.get(c.labelId));
      values.push_back(c.value);
    }
    optionPopup.show(I18N.get(entry.labelId), labels.data(), static_cast<int>(labels.size()), currentIdx,
                     [values](const int selected) {
                       if (selected >= 0 && selected < static_cast<int>(values.size())) {
                         SETTINGS.shortPwrBtn = values[static_cast<size_t>(selected)];
                         SETTINGS.saveToFile();
                       }
                     });
  } else if (entry.isPowerLong) {
    for (const auto& c : kPowerLongChoices) {
      if (c.value == CrossPointSettings::BTN_TOGGLE_FRONTLIGHT && !Frontlight.present()) continue;
      if (c.value == SETTINGS.longPwrBtn) currentIdx = static_cast<int>(values.size());
      labels.push_back(I18N.get(c.labelId));
      values.push_back(c.value);
    }
    optionPopup.show(I18N.get(entry.labelId), labels.data(), static_cast<int>(labels.size()), currentIdx,
                     [values](const int selected) {
                       if (selected >= 0 && selected < static_cast<int>(values.size())) {
                         SETTINGS.longPwrBtn = values[static_cast<size_t>(selected)];
                         SETTINGS.saveToFile();
                       }
                     });
  } else if (entry.field) {
    const uint8_t currentVal = SETTINGS.*(entry.field);
    for (const auto& c : kReaderButtonChoices) {
      if (c.value == CrossPointSettings::BTN_TOGGLE_FRONTLIGHT && !Frontlight.present()) continue;
      if (c.value == currentVal) currentIdx = static_cast<int>(values.size());
      labels.push_back(I18N.get(c.labelId));
      values.push_back(c.value);
    }
    const auto fieldPtr = entry.field;
    optionPopup.show(I18N.get(entry.labelId), labels.data(), static_cast<int>(labels.size()), currentIdx,
                     [values, fieldPtr](const int selected) {
                       if (selected >= 0 && selected < static_cast<int>(values.size())) {
                         SETTINGS.*fieldPtr = values[static_cast<size_t>(selected)];
                         SETTINGS.saveToFile();
                       }
                     });
  }

  requestUpdate();
}

void ButtonCustomizationActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  for (size_t i = 0; i < entries.size(); ++i) {
    const Entry& e = entries[i];
    if (e.isReset) {
      rowValues_[i].clear();
    } else if (e.isPowerShort) {
      rowValues_[i] = labelForShortPower(SETTINGS.shortPwrBtn);
    } else if (e.field) {
      rowValues_[i] = labelForButtonAction(SETTINGS.*(e.field));
    }
    rowItems_[i].value = rowValues_[i].empty() ? nullptr : rowValues_[i].c_str();
  }

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(entries.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = 8;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}

void ButtonCustomizationActivity::render(RenderLock&& lock) {
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}
