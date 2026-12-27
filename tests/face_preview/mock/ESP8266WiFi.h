#pragma once
#include <Arduino.h>
struct MockIP { String toString() const { return "192.168.1.50"; } };
struct MockWiFi { MockIP localIP() const { return {}; } };
inline MockWiFi WiFi;
