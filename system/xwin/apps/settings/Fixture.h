#pragma once

#ifndef EWOK_SETTINGS_FIXTURE
#error "Sample hardware is only for the disposable QEMU fixture."
#endif

#include <string>
#include <string.h>

static std::string fixtureReply(const char* page, const char* cmd) {
    if (!strcmp(page, "wifi")) {
        if (!strcmp(cmd, "state"))
            return R"({"ssid":"Studio 5G","bssid":"02:AA:BB:CC:DD:00","channel":36,"auth":"WPA2","rssi":-42,"state":"connected","mac":"02:00:00:00:00:01","ip":"192.0.2.10"})";
        if (!strcmp(cmd, "list"))
            return R"([
                {"ssid":"Studio 5G","bssid":"02:AA:BB:CC:DD:00","channel":36,"auth":"WPA2","rssi":-42},
                {"ssid":"Library","bssid":"02:AA:BB:CC:DD:01","channel":11,"auth":"WPA2","rssi":-49},
                {"ssid":"Garden","bssid":"02:AA:BB:CC:DD:02","channel":1,"auth":"WPA2","rssi":-56},
                {"ssid":"Guest Wi-Fi","bssid":"02:AA:BB:CC:DD:03","channel":6,"auth":"open","rssi":-63},
                {"ssid":"Lobby","bssid":"02:AA:BB:CC:DD:04","channel":36,"auth":"WPA2","rssi":-70},
                {"ssid":"Cafe","bssid":"02:AA:BB:CC:DD:05","channel":11,"auth":"WPA2","rssi":-77},
                {"ssid":"Workshop","bssid":"02:AA:BB:CC:DD:06","channel":1,"auth":"WPA2","rssi":-84},
                {"ssid":"Office","bssid":"02:AA:BB:CC:DD:07","channel":6,"auth":"WPA2","rssi":-91}
            ])";
        if (!strcmp(cmd, "scan")) return "ok";
    }
    if (!strcmp(page, "bluetooth")) {
        if (!strcmp(cmd, "state"))
            return "state powered=1 ready=1 scanning=0 devices=2 pending=0";
        if (!strcmp(cmd, "devices"))
            return "0: device 02:01:02:03:04:05 class=0x0 rssi=-45 connected=1 paired=1 name=Studio Keyboard\n"
                   "1: device 02:01:02:03:04:06 class=0x0 rssi=-72 connected=0 paired=0 name=Headphones\n"
                   "devices_done count=2";
    }
    if (!strcmp(page, "network") && !strcmp(cmd, "ip"))
        return R"([{"ip":"192.0.2.10","mac":"02:00:00:00:00:01","netmask":"255.255.255.0","gateway":"192.0.2.1","broadcast":"192.0.2.255"}])";
    return "";
}
