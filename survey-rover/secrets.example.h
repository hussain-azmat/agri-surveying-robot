#pragma once
// Copy to secrets.h (git-ignored) and fill in. A build that can see secrets.h copies these into the rover's flash at boot.
// The released OTA firmware is built WITHOUT secrets.h, so the public binary contains no credentials.
#define SECRET_WIFI_SSID "your hotspot name"
#define SECRET_WIFI_PASS "your hotspot password"
#define SECRET_GITHUB_TOKEN "github_pat_... (fine-grained, this repo only, Contents: read and write)"
