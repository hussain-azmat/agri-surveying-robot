#pragma once
#include <Arduino.h>
#include <Preferences.h>

// WiFi name, WiFi password and the GitHub token live in the ESP32's flash (NVS), NOT in the firmware binary.
// That keeps the OTA image published on GitHub free of secrets (the repo is public).
//
//  * A USB build made from a folder that contains secrets.h copies the values into flash at every boot.
//  * The released OTA build (tools/publish_survey.py) is made WITHOUT secrets.h: it just reads what is in flash,
//    so an OTA update keeps working with the credentials that were provisioned over USB.
#if __has_include("secrets.h")
#include "secrets.h"
#define HAVE_SECRETS 1
#endif

String credSsid, credPass, credToken;

void loadCredentials() {
  Preferences p;
  p.begin("survey", false);
#ifdef HAVE_SECRETS
  p.putString("ssid", SECRET_WIFI_SSID);
  p.putString("pass", SECRET_WIFI_PASS);
  p.putString("token", SECRET_GITHUB_TOKEN);
#endif
  credSsid  = p.getString("ssid", "");
  credPass  = p.getString("pass", "");
  credToken = p.getString("token", "");
  p.end();
  if (credSsid.length() == 0 || credToken.length() == 0) {
    Serial.println("No WiFi/GitHub credentials in flash: flash once over USB from a folder that has secrets.h. Driving still works; OTA and log upload are skipped.");
  }
}
