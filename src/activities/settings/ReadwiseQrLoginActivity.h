#pragma once

#include <DNSServer.h>
#include <HalPowerManager.h>
#include <WebServer.h>

#include <memory>
#include <string>

#include "activities/Activity.h"

// Starts a lightweight local HTTP server (on the user's Wi-Fi network or a
// fallback hotspot) and displays a scannable QR code on the E-Ink screen so
// the user can paste their Readwise Access Token from a phone browser.
class ReadwiseQrLoginActivity final : public Activity {
 public:
  ReadwiseQrLoginActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;
  bool preventAutoSleep() override { return state == State::SERVING; }
  bool skipLoopDelay() override { return state == State::SERVING; }

 private:
  enum class State {
    CONNECTING_WIFI,
    SERVING,
    VALIDATING,
    DONE,
    ERROR,
  };

  State state = State::CONNECTING_WIFI;
  bool isApMode = false;
  bool wifiUsed = false;
  std::string serverUrl;
  std::string networkLabel;
  std::string statusText;
  std::string receivedToken;
  unsigned long autoCloseAt = 0;

  std::unique_ptr<HalPowerManager::Lock> powerLock;
  std::unique_ptr<WebServer> server;
  std::unique_ptr<DNSServer> dnsServer;

  void startLocalServer();
  void stopLocalServer();
  void startApFallback();
  void handleIncomingToken();
};
