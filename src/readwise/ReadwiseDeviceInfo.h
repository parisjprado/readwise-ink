#pragma once

#include <BoardConfig.h>
#include <HalGPIO.h>

namespace readwise {

struct DeviceMetadata {
  const char* vendor;
  const char* model;
  const char* type;  // "E-Reader" per Readwise Books API v1 DeviceInfo enum
};

// Returns the human-readable device identity reported in Readwise Books
// reading sessions so sessions clearly show which e-reader was used.
inline DeviceMetadata currentDeviceMetadata() {
#if FREEINK_DEVICE_X4 || FREEINK_DEVICE_X3
  if (gpio.deviceIsX3()) {
    return {"Xteink", "Xteink X3", "E-Reader"};
  }
  return {"Xteink", "Xteink X4", "E-Reader"};
#elif FREEINK_DEVICE_X4PRO
  return {"Xteink", "Xteink X4 Pro", "E-Reader"};
#elif FREEINK_DEVICE_X4CLASSIC
  return {"Xteink", "Xteink X4 Classic", "E-Reader"};
#elif FREEINK_DEVICE_PICCO
  return {"BOOX", "BOOX Picco", "E-Reader"};
#elif FREEINK_DEVICE_STICKY
  return {"Seeed Studio", "reTerminal Sticky", "E-Reader"};
#elif FREEINK_DEVICE_PAPERMONO
  return {"M5Stack", "M5PaperMono", "E-Reader"};
#elif FREEINK_DEVICE_METALIO_EINK4
  return {"Metalio", "Metalio E-Ink 4", "E-Reader"};
#elif FREEINK_DEVICE_EEGO_A4
  return {"EEGO", "EEGO A4", "E-Reader"};
#elif FREEINK_DEVICE_ONEPAGE
  return {"OnePage", "OnePage Reader", "E-Reader"};
#else
  return {"Readwise Ink", BoardConfig::ACTIVE.name, "E-Reader"};
#endif
}

}  // namespace readwise
