#include "ReadwiseQrLoginActivity.h"

#include <ESPmDNS.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <vector>

#include "MappedInputManager.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "readwise/ReadwiseClient.h"
#include "readwise/ReadwiseCredentialStore.h"
#include "util/QrUtils.h"

namespace {
constexpr const char* AP_SSID = "Readwise-Ink-Login";
constexpr const char* MDNS_HOST = "readwise-ink";
constexpr int QR_SIZE = 200;

constexpr const char* LOGIN_PAGE_HTML = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Readwise Ink Login</title>
<style>
  :root{color-scheme:light dark}
  body{font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;max-width:440px;margin:0 auto;padding:24px 18px;line-height:1.5;background:#f7f7f5;color:#141413}
  @media(prefers-color-scheme:dark){body{background:#121212;color:#f2f2ef}.card{background:#1d1d1c;border-color:#333}input{background:#121212;color:#f2f2ef;border-color:#444}.hint{color:#aaa}}
  .card{background:#fff;border:1px solid #e2e2dd;border-radius:14px;padding:22px;box-shadow:0 2px 10px rgba(0,0,0,.05)}
  .brand{display:flex;align-items:center;gap:12px;margin-bottom:14px}
  .brand svg{width:32px;height:32px;flex:0 0 auto}
  h1{font-size:1.25rem;margin:0}
  p{margin:8px 0 14px;font-size:.95rem}
  a.btn-link{display:inline-block;margin-bottom:16px;color:#0b66c3;font-weight:600;text-decoration:none}
  label{display:block;font-weight:600;font-size:.9rem;margin-bottom:6px}
  input[type=text]{width:100%;box-sizing:border-box;padding:12px;font-size:1rem;border:1px solid #ccc;border-radius:8px;margin-bottom:14px}
  button{width:100%;padding:13px;font-size:1rem;font-weight:600;border:0;border-radius:8px;background:#141413;color:#fff;cursor:pointer}
  @media(prefers-color-scheme:dark){button{background:#f2f2ef;color:#121212}}
  .hint{font-size:.82rem;color:#666;margin-top:12px}
</style>
</head>
<body>
<div class="card">
  <div class="brand">
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 988 988"><g transform="translate(0,988) scale(0.1,-0.1)" fill="currentColor"><path d="M2182 7558 l3 -173 111 -11 c214 -23 313 -53 385 -121 56 -52 83 -111 99 -213 8 -55 10 -641 8 -2235 l-3 -2160 -22 -63 c-57 -168 -153 -225 -440 -261 l-138 -17 -3 -172 -2 -172 1295 0 1295 0 0 174 0 174 -86 7 c-259 21 -409 87 -465 202 -54 112 -53 82 -56 1141 l-4 982 203 -2 202 -3 801 -1337 800 -1337 858 0 857 -1 0 173 0 173 -73 12 c-227 35 -391 133 -530 314 -42 55 -1237 1985 -1288 2080 -8 14 -5 18 13 22 441 87 725 216 933 424 172 171 276 389 331 687 26 141 27 567 1 702 -90 476 -330 770 -777 954 -253 105 -515 160 -990 211 -71 7 -633 12 -1713 15 l-1607 4 2 -173z m3671 -523 c-38 -146 -13 -605 58 -1080 17 -110 33 -228 36 -261 5 -60 4 -63 -30 -100 l-35 -38 -168 -8 c-705 -31 -1246 -141 -1500 -303 l-57 -37 54 61 c179 200 1654 1828 1656 1827 1 -1 -5 -28 -14 -61z"/></g></svg>
    <h1>Readwise Ink</h1>
  </div>
  <p>Paste your Readwise Access Token below to connect your e-reader to Readwise Books.</p>
  <a class="btn-link" href="https://readwise.io/access_token" target="_blank" rel="noopener">Get your Readwise Access Token &rarr;</a>
  <form method="POST" action="/token">
    <label for="token">Readwise Access Token</label>
    <input id="token" name="token" type="text" autocomplete="off" autocapitalize="none" spellcheck="false" placeholder="Paste token here..." required>
    <button type="submit">Save &amp; Connect</button>
  </form>
  <p class="hint">Your token is stored locally on your e-reader and sent only to readwise.io.</p>
</div>
</body>
</html>)HTML";

constexpr const char* SAVED_PAGE_HTML = R"HTML(<!doctype html>
<html lang="en">
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Token Sent</title>
<style>body{font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;max-width:440px;margin:40px auto;padding:24px;text-align:center}h1{font-size:1.3rem}</style>
</head>
<body><h1>Token Received!</h1><p>Check your Readwise Ink screen to confirm sign-in. You can close this page now.</p></body>
</html>)HTML";
}  // namespace

ReadwiseQrLoginActivity::ReadwiseQrLoginActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("ReadwiseQrLogin", renderer, mappedInput) {}

void ReadwiseQrLoginActivity::onEnter() {
  Activity::onEnter();

  if (auto* fcm = renderer.getFontCacheManager()) {
    RenderLock lock;
    fcm->releaseSdFontCaches();
  }

  state = State::CONNECTING_WIFI;
  isApMode = false;
  receivedToken.clear();
  autoCloseAt = 0;

  if (WiFi.status() == WL_CONNECTED) {
    networkLabel = WiFi.SSID().c_str();
    startLocalServer();
    return;
  }

  // Ask the user to join Wi-Fi first; if cancelled, fall back to a local AP hotspot
  // so they can still paste their token from their phone!
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, false),
                         [this](const ActivityResult& result) {
                           if (!result.isCancelled && WiFi.status() == WL_CONNECTED) {
                             wifiUsed = true;
                             networkLabel = WiFi.SSID().c_str();
                             trustedtime::startSync();
                             startLocalServer();
                           } else {
                             startApFallback();
                           }
                         });
}

void ReadwiseQrLoginActivity::onExit() {
  stopLocalServer();
  powerLock.reset();
  if (isApMode) {
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
  } else if (wifiUsed && WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
  }
  Activity::onExit();
}

void ReadwiseQrLoginActivity::startApFallback() {
  isApMode = true;
  wifiUsed = true;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID);
  delay(150);
  networkLabel = AP_SSID;
  dnsServer = std::make_unique<DNSServer>();
  dnsServer->start(53, "*", WiFi.softAPIP());
  startLocalServer();
}

void ReadwiseQrLoginActivity::startLocalServer() {
  wifiUsed = true;
  if (!powerLock) {
    powerLock = std::make_unique<HalPowerManager::Lock>();
  }
  const IPAddress ip = isApMode ? WiFi.softAPIP() : WiFi.localIP();
  const std::string nextUrl = "http://" + std::string(ip.toString().c_str()) + "/";

  MDNS.end();
  MDNS.begin(MDNS_HOST);

  server = std::make_unique<WebServer>(80);
  server->on("/", HTTP_GET, [this]() { server->send(200, "text/html; charset=utf-8", LOGIN_PAGE_HTML); });
  server->on("/token", HTTP_POST, [this]() {
    String tok = server->arg("token");
    tok.trim();
    if (tok.isEmpty()) {
      server->send(400, "text/plain", "Token cannot be empty");
      return;
    }
    receivedToken = tok.c_str();
    server->send(200, "text/html; charset=utf-8", SAVED_PAGE_HTML);
  });
  server->onNotFound([this]() {
    server->sendHeader("Location", serverUrl.c_str(), true);
    server->send(302, "text/plain", "");
  });
  server->begin();

  {
    RenderLock lock(*this);
    serverUrl = nextUrl;
    state = State::SERVING;
    statusText = isApMode ? tr(STR_READWISE_QR_AP_HINT) : tr(STR_READWISE_QR_STA_HINT);
  }
  requestUpdate(true);
}

void ReadwiseQrLoginActivity::stopLocalServer() {
  if (server) {
    server->stop();
    server.reset();
  }
  if (dnsServer) {
    dnsServer->stop();
    dnsServer.reset();
  }
  MDNS.end();
}

void ReadwiseQrLoginActivity::handleIncomingToken() {
  const std::string token = receivedToken;
  receivedToken.clear();
  stopLocalServer();

  {
    RenderLock lock(*this);
    state = State::VALIDATING;
    statusText = tr(STR_READWISE_VALIDATING);
  }
  requestUpdateAndWait();

  if (isApMode) {
    // No internet in AP hotspot mode: save immediately; validated on first Wi-Fi sync.
    READWISE_STORE.setToken(token);
    READWISE_STORE.saveToFile();
    {
      RenderLock lock(*this);
      state = State::DONE;
      statusText = tr(STR_READWISE_TOKEN_SAVED);
      autoCloseAt = millis() + 2000;
    }
    requestUpdate(true);
    return;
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

  {
    RenderLock lock(*this);
    if (valid) {
      READWISE_STORE.setToken(token);
      READWISE_STORE.saveToFile();
      state = State::DONE;
      statusText = tr(STR_READWISE_CONNECTED);
      autoCloseAt = millis() + 1800;
    } else {
      state = State::ERROR;
      statusText = err.empty() ? tr(STR_READWISE_INVALID_TOKEN) : err;
    }
  }
  requestUpdate(true);
}

void ReadwiseQrLoginActivity::loop() {
  if (state == State::SERVING) {
    if (dnsServer) dnsServer->processNextRequest();
    if (server) server->handleClient();
    if (!receivedToken.empty()) {
      handleIncomingToken();
      return;
    }
  }

  if (autoCloseAt > 0 && millis() >= autoCloseAt) {
    finish();
    return;
  }

  int tapX = 0, tapY = 0;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      (state == State::ERROR &&
       (mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(tapX, tapY))) ||
      (state == State::DONE &&
       (mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(tapX, tapY))) ||
      mappedInput.wasBackGesture()) {
    finish();
  }
}

void ReadwiseQrLoginActivity::render(RenderLock&&) {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const Rect headerRect = UITheme::getInstance().getHeaderRect(renderer, true, false);

  renderer.clearScreen();
  GUI.drawHeader(renderer, headerRect, tr(STR_READWISE_QR_LOGIN));

  const int bodyTop = std::max(safe.y, headerRect.y + headerRect.height);
  const int bodyBottom = safe.y + safe.height;
  constexpr int kSideMargin = 16;
  const Rect body{safe.x + kSideMargin, bodyTop, std::max(1, safe.width - kSideMargin * 2),
                  std::max(1, bodyBottom - bodyTop)};

  if (state == State::SERVING) {
    std::string wifiText;
    const int wifiFont = isApMode ? UI_10_FONT_ID : SMALL_FONT_ID;
    const auto wifiStyle = isApMode ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int wifiLineH = renderer.getLineHeight(wifiFont);
    constexpr int gapWifiToQr = 12;
    if (!networkLabel.empty()) {
      char wifiRaw[96];
      snprintf(wifiRaw, sizeof(wifiRaw), tr(STR_READWISE_WIFI_PREFIX), networkLabel.c_str());
      wifiText = renderer.truncatedText(wifiFont, wifiRaw, body.width, wifiStyle);
    }

    constexpr int gapQrToUrl = 14;
    const std::string urlText = renderer.truncatedText(UI_10_FONT_ID, serverUrl.c_str(), body.width, EpdFontFamily::BOLD);
    const int urlLineH = renderer.getLineHeight(UI_10_FONT_ID);

    std::string mdnsText;
    constexpr int gapUrlToMdns = 6;
    const int smallLineH = renderer.getLineHeight(SMALL_FONT_ID);
    if (!isApMode) {
      char mdnsRaw[64];
      snprintf(mdnsRaw, sizeof(mdnsRaw), "%s%s.local/", tr(STR_OR_HTTP_PREFIX), MDNS_HOST);
      mdnsText = renderer.truncatedText(SMALL_FONT_ID, mdnsRaw, body.width);
    }

    constexpr int gapToHint = 10;
    const auto hintLines = statusText.empty() ? std::vector<std::string>{}
                                              : renderer.wrappedText(SMALL_FONT_ID, statusText.c_str(), body.width, 2);
    const int hintH = static_cast<int>(hintLines.size()) * smallLineH;

    const int textAndGapsH = (wifiText.empty() ? 0 : wifiLineH + gapWifiToQr) + gapQrToUrl + urlLineH +
                             (mdnsText.empty() ? 0 : gapUrlToMdns + smallLineH) +
                             (hintH > 0 ? gapToHint + hintH : 0);

    // Center the QR code and surrounding labels as one block inside the area
    // between header bottom and button hints, shrinking the QR on short screens.
    constexpr int kMinEdgePad = 8;
    const int maxQrH = std::max(96, body.height - textAndGapsH - 2 * kMinEdgePad);
    const int qrSize = std::min({QR_SIZE, maxQrH, std::max(96, body.width - 16)});
    const int totalH = qrSize + textAndGapsH;
    int y = body.y + std::max(0, (body.height - totalH) / 2);

    if (!wifiText.empty()) {
      UITheme::drawCenteredText(renderer, body, wifiFont, y, wifiText.c_str(), true, wifiStyle);
      y += wifiLineH + gapWifiToQr;
    }

    const int qrX = body.x + (body.width - qrSize) / 2;
    QrUtils::drawQrCode(renderer, Rect{qrX, y, qrSize, qrSize}, serverUrl);
    y += qrSize + gapQrToUrl;

    UITheme::drawCenteredText(renderer, body, UI_10_FONT_ID, y, urlText.c_str(), true, EpdFontFamily::BOLD);
    y += urlLineH;

    if (!mdnsText.empty()) {
      y += gapUrlToMdns;
      UITheme::drawCenteredText(renderer, body, SMALL_FONT_ID, y, mdnsText.c_str());
      y += smallLineH;
    }

    if (!hintLines.empty()) {
      y += gapToHint;
      for (const auto& line : hintLines) {
        UITheme::drawCenteredText(renderer, body, SMALL_FONT_ID, y, line.c_str());
        y += smallLineH;
      }
    }
  } else {
    const auto statusLines = statusText.empty()
                                 ? std::vector<std::string>{}
                                 : renderer.wrappedText(UI_12_FONT_ID, statusText.c_str(), body.width, 3,
                                                        EpdFontFamily::BOLD);
    const auto errorLines = state == State::ERROR
                                ? renderer.wrappedText(SMALL_FONT_ID, tr(STR_PRESS_BACK_RETURN), body.width, 2)
                                : std::vector<std::string>{};
    const int h12 = renderer.getLineHeight(UI_12_FONT_ID);
    const int hSmall = renderer.getLineHeight(SMALL_FONT_ID);
    const int totalStatusH = static_cast<int>(statusLines.size()) * h12 +
                             (errorLines.empty() ? 0 : 12 + static_cast<int>(errorLines.size()) * hSmall);
    int y = body.y + std::max(0, (body.height - totalStatusH) / 2);
    for (const auto& line : statusLines) {
      UITheme::drawCenteredText(renderer, body, UI_12_FONT_ID, y, line.c_str(), true, EpdFontFamily::BOLD);
      y += h12;
    }
    if (!errorLines.empty()) {
      y += 12;
      for (const auto& line : errorLines) {
        UITheme::drawCenteredText(renderer, body, SMALL_FONT_ID, y, line.c_str());
        y += hSmall;
      }
    }
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
