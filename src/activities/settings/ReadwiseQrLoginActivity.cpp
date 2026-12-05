#include "ReadwiseQrLoginActivity.h"

#include <ESPmDNS.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>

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
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const Rect content = UITheme::getContentArea(renderer);

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_READWISE_QR_LOGIN));

  if (state == State::SERVING) {
    int y = content.y + metrics.verticalSpacing;
    int headerLinesH = 0;
    if (!networkLabel.empty()) {
      char wifiLine[96];
      snprintf(wifiLine, sizeof(wifiLine), tr(STR_READWISE_WIFI_PREFIX), networkLabel.c_str());
      const int fontId = isApMode ? UI_10_FONT_ID : SMALL_FONT_ID;
      renderer.drawCenteredText(fontId, y, wifiLine, true, isApMode ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      headerLinesH = renderer.getLineHeight(fontId) + 10;
      y += headerLinesH;
    }

    const int footerLinesH = renderer.getLineHeight(UI_10_FONT_ID) + 8 +
                             (isApMode ? 0 : (renderer.getLineHeight(SMALL_FONT_ID) + 8)) +
                             renderer.getLineHeight(SMALL_FONT_ID) + 16;
    const int availH = std::max(96, (content.y + content.height) - y - footerLinesH);
    const int qrSize = std::min({QR_SIZE, availH, content.width - 32});
    const int qrX = content.x + (content.width - qrSize) / 2;
    QrUtils::drawQrCode(renderer, Rect{qrX, y, qrSize, qrSize}, serverUrl);
    y += qrSize + 12;

    renderer.drawCenteredText(UI_10_FONT_ID, y, serverUrl.c_str(), true, EpdFontFamily::BOLD);
    y += renderer.getLineHeight(UI_10_FONT_ID) + 6;

    if (!isApMode) {
      char mdnsLine[64];
      snprintf(mdnsLine, sizeof(mdnsLine), "%s%s.local/", tr(STR_OR_HTTP_PREFIX), MDNS_HOST);
      renderer.drawCenteredText(SMALL_FONT_ID, y, mdnsLine);
      y += renderer.getLineHeight(SMALL_FONT_ID) + 8;
    }

    renderer.drawCenteredText(SMALL_FONT_ID, y, statusText.c_str());
  } else {
    const int centerY = content.y + content.height / 2 - 20;
    renderer.drawCenteredText(UI_12_FONT_ID, centerY, statusText.c_str(), true, EpdFontFamily::BOLD);
    if (state == State::ERROR) {
      renderer.drawCenteredText(SMALL_FONT_ID, centerY + 34, tr(STR_PRESS_BACK_RETURN));
    }
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
