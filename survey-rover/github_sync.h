#pragma once
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <base64.h>
#include <time.h>
#include "config.h"
#include "credentials.h"

bool connectWiFi(unsigned long timeoutMs = 10000) {
  if (WiFi.status() == WL_CONNECTED) return true;
  if (credSsid.length() == 0) return false;
  WiFi.mode(WIFI_STA);
  WiFi.begin(credSsid.c_str(), credPass.c_str());
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < timeoutMs) {
    digitalWrite(STATUS_LED, !digitalRead(STATUS_LED));
    delay(200);
  }
  return WiFi.status() == WL_CONNECTED;
}

// Fetch raw file bytes from GitHub API (works for both public & private repos via PAT)
bool fetchGitHubRaw(const char* repoPath, HTTPClient& http, WiFiClientSecure& client) {
  String url = "https://api.github.com/repos/" + String(GITHUB_OWNER) + "/" +
               String(GITHUB_REPO) + "/contents/" + String(repoPath) +
               "?ref=" + String(GITHUB_BRANCH);

  if (credToken.length() == 0) return false;
  client.setInsecure();
  http.begin(client, url);
  http.addHeader("Authorization", "Bearer " + credToken);
  http.addHeader("Accept", "application/vnd.github.raw+json");
  http.addHeader("X-GitHub-Api-Version", "2022-11-28");
  http.addHeader("User-Agent", "ESP32-Agri-Rover");

  int code = http.GET();
  if (code != 200) {
    Serial.printf("GitHub GET %s failed: HTTP %d\n", repoPath, code);
    http.end();
    return false;
  }
  return true;
}

// Checks firmware/version.txt on GitHub; if different from FIRMWARE_VERSION, downloads & flashes rover.bin
void checkAndApplyOTA() {
  if (!connectWiFi(8000)) {
    Serial.println("OTA skipped: no Wi-Fi connection.");
    return;
  }

  configTime(0, 0, "pool.ntp.org", "time.nist.gov");

  WiFiClientSecure client;
  HTTPClient http;

  if (!fetchGitHubRaw(OTA_VERSION_PATH, http, client)) return;
  String remoteVersion = http.getString();
  http.end();
  remoteVersion.trim();

  Serial.printf("Local FW: %s | GitHub FW: %s\n", FIRMWARE_VERSION, remoteVersion.c_str());
  if (remoteVersion.length() == 0 || remoteVersion == FIRMWARE_VERSION) {
    Serial.println("Firmware is up to date.");
    return;
  }

  Serial.println("New firmware found! Downloading & flashing OTA...");
  if (!fetchGitHubRaw(OTA_BINARY_PATH, http, client)) return;

  int contentLen = http.getSize();
  if (contentLen <= 0 || !Update.begin(contentLen)) {
    Serial.println("OTA Update.begin() failed (check partition scheme / binary size).");
    http.end();
    return;
  }

  // Rapid LED flicker during flash write
  WiFiClient* stream = http.getStreamPtr();
  uint8_t buff[1024];
  int written = 0;
  while (http.connected() && (written < contentLen)) {
    size_t avail = stream->available();
    if (avail) {
      int c = stream->readBytes(buff, min(avail, sizeof(buff)));
      Update.write(buff, c);
      written += c;
      digitalWrite(STATUS_LED, !digitalRead(STATUS_LED));
    }
    delay(1);
  }
  http.end();

  if (Update.end(true) && Update.isFinished()) {
    Serial.println("OTA flash complete! Rebooting into new firmware...");
    delay(500);
    ESP.restart();
  } else {
    Serial.printf("OTA failed, error #: %d\n", Update.getError());
  }
}

String makeCsvFilePath() {
  struct tm timeinfo;
  char path[64];
  if (getLocalTime(&timeinfo, 1000)) {
    strftime(path, sizeof(path), "logs/run_%Y%m%d_%H%M%S.csv", &timeinfo);
  } else {
    snprintf(path, sizeof(path), "logs/run_%lu.csv", millis());
  }
  return String(path);
}

bool uploadCsvToGitHub(const String& csvContent) {
  if (!connectWiFi(15000)) {
    Serial.println("CSV upload failed: Wi-Fi disconnected.");
    return false;
  }

  if (credToken.length() == 0) {
    Serial.println("CSV upload skipped: no GitHub token in flash.");
    return false;
  }

  String filePath = makeCsvFilePath();
  String encoded = base64::encode(csvContent);
  encoded.replace("\n", "");

  String url = "https://api.github.com/repos/" + String(GITHUB_OWNER) + "/" +
               String(GITHUB_REPO) + "/contents/" + filePath;

  String payload = "{\"message\":\"Rover run log: " + filePath +
                   "\",\"branch\":\"" + String(GITHUB_BRANCH) +
                   "\",\"content\":\"" + encoded + "\"}";

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.begin(client, url);
  http.addHeader("Authorization", "Bearer " + credToken);
  http.addHeader("Accept", "application/vnd.github+json");
  http.addHeader("X-GitHub-Api-Version", "2022-11-28");
  http.addHeader("User-Agent", "ESP32-Agri-Rover");
  http.addHeader("Content-Type", "application/json");

  int httpCode = http.PUT(payload);
  String response = http.getString();
  http.end();

  if (httpCode == 201 || httpCode == 200) {
    Serial.println("CSV uploaded to GitHub: " + filePath);
    return true;
  } else {
    Serial.printf("GitHub upload error HTTP %d: %s\n", httpCode, response.c_str());
    return false;
  }
}
