#pragma once
#include <ewoksys/session.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "SettingsJson.h"
#include <string>
#include <vector>

// Only SSIDs are remembered. Authentication and passwords stay with xwifi.
class Bookmarks {
    std::string home;
    uint32_t generation = 0;
    typedef std::vector<std::string> Names;

    std::string readFile(const std::string& path) {
        struct stat st;
        if (lstat(path.c_str(), &st) || !S_ISREG(st.st_mode) ||
            st.st_size <= 0 || st.st_size > 32768) return "";
        int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
        if (fd < 0) return "";
        std::string data;
        char buf[512];
        while (data.size() < (size_t)st.st_size) {
            int n = read(fd, buf, sizeof buf);
            if (n <= 0) break;
            data.append(buf, n);
        }
        close(fd);
        return data.size() == (size_t)st.st_size ? data : "";
    }

    std::string file(int slot) {
        return home + (slot ? "/.settings-wifi-1" : "/.settings-wifi-0");
    }

    // Each native slot contains a generation and length-prefixed SSIDs.
    // A truncated write must never hide a previous complete generation.
    void loadSlot(int slot) {
        std::string raw = readFile(file(slot));
        if (raw.size() < 5) return;
        uint32_t version;
        memcpy(&version, raw.c_str(), 4);
        if (version <= generation || int(version & 1) != slot) return;
        unsigned count = (unsigned char)raw[4];
        if (count > 64) return;
        size_t off = 5;
        Names list;
        for (unsigned i = 0; i < count; ++i) {
            if (off >= raw.size()) return;
            unsigned len = (unsigned char)raw[off++];
            if (!len || off + len > raw.size()) return;
            list.push_back(raw.substr(off, len));
            off += len;
        }
        if (off != raw.size()) return;
        names = list;
        generation = version;
    }

    // FNV-1a entry ID for /apps/settings/res/App.tsx. Import the newest
    // legacy [generation, entries] snapshot without changing its files.
    int importLegacy(int slot, int best) {
        std::string path = home + "/.nsh/9f263298028bc2ba-" + char('0' + slot);
        std::string raw = readFile(path);
        if (raw.empty() || raw[raw.size()-1] != ']') return best;
        json_var_t* root = SettingsJson::parse(raw.c_str(),'[');
        if (!root) return best;
        if (json_var_array_size(root) == 2) {
            int version = json_var_get_int(json_var_array_get_var(root, 0));
            auto entries = json_var_array_get_var(root, 1);
            if (version > best && (version & 1) == slot && entries && entries->json_is_array) {
                for (unsigned i=0; i<json_var_array_size(entries); ++i) {
                    auto pair = json_var_array_get_var(entries, i);
                    if (!pair || json_var_array_size(pair) != 2) continue;
                    auto k = json_var_array_get_var(pair, 0);
                    auto v = json_var_array_get_var(pair, 1);
                    if (!k || k->type != JSON_V_STRING || strcmp(json_var_get_str(k), "settings.knownNetworks") ||
                        !v || v->type != JSON_V_STRING) continue;
                    auto list = SettingsJson::parse(json_var_get_str(v),'[');
                    if (!list) continue;
                    if (list->json_is_array) {
                        names.clear();
                        for (unsigned j=0; j<json_var_array_size(list) && names.size()<64; ++j) {
                            auto n = json_var_array_get_var(list, j);
                            if (n && n->type == JSON_V_STRING) {
                                std::string s = json_var_get_str(n);
                                if (!s.empty() && s.size() <= 255) names.push_back(s);
                            }
                        }
                        best = version;
                    }
                    json_var_unref(list);
                }
            }
        }
        json_var_unref(root);
        return best;
    }
public:
    Names names;
    void load() {
        session_info_t user = {};
        struct stat st;
        if (session_get_by_uid(getuid(), &user) || strncmp(user.home, "/home/", 6) ||
            !user.home[6] || user.home[6] == '.' || strchr(user.home+6, '/') ||
            lstat(user.home, &st) || !S_ISDIR(st.st_mode)) return;
        home = user.home;
        loadSlot(0);
        loadSlot(1);
        if (!generation) importLegacy(1, importLegacy(0, 0));
    }
    bool contains(const std::string& ssid) const {
        for (const auto& s: names) if (s == ssid) return true;
        return false;
    }
    bool change(const std::string& ssid, bool add) {
        if (ssid.empty() || ssid.size() > 255) return false;
        Names next;
        if (add) next.push_back(ssid);
        for (const auto& s: names)
            if (s != ssid && next.size() < 64) next.push_back(s);
        if (!home.empty()) {
            uint32_t version = generation + 1;
            std::string raw((const char*)&version, 4);
            raw += char(next.size());
            for (const auto& s: next) {
                raw += char(s.size());
                raw += s;
            }
            int fd = open(file(version & 1).c_str(), O_WRONLY | O_NOFOLLOW | O_CREAT | O_TRUNC, 0600);
            if (fd < 0) return false;
            size_t off = 0;
            while (off < raw.size()) {
                int n = write(fd, raw.c_str()+off, raw.size()-off);
                if (n <= 0) break;
                off += n;
            }
            if (close(fd) || off != raw.size()) return false;
            generation = version;
        }
        names = next;
        return true;
    }
};
