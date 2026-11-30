#ifndef SETTINGS_H
#define SETTINGS_H

/* 主机侧测试用的 settings.h 桩件：用进程内 map 模拟 NVS。
 * 语义必须和固件里的 Settings 一致：GetString 读不到时返回默认值，
 * SetString 写入后同 namespace 的后续实例都能读到。 */

#include <cstdint>
#include <iterator>
#include <map>
#include <string>

class Settings {
public:
    Settings(const std::string& ns, bool read_write = false) : ns_(ns), read_write_(read_write) {}
    ~Settings() {}

    std::string GetString(const std::string& key, const std::string& default_value = "") {
        auto it = Store().find(ns_ + "/" + key);
        if (it == Store().end()) {
            return default_value;
        }
        return it->second;
    }

    void SetString(const std::string& key, const std::string& value) {
        Store()[ns_ + "/" + key] = value;
    }

    int32_t GetInt(const std::string& key, int32_t default_value = 0) {
        auto it = Store().find(ns_ + "/" + key);
        if (it == Store().end()) {
            return default_value;
        }
        return static_cast<int32_t>(std::stol(it->second));
    }

    void SetInt(const std::string& key, int32_t value) {
        Store()[ns_ + "/" + key] = std::to_string(value);
    }

    bool GetBool(const std::string& key, bool default_value = false) {
        auto it = Store().find(ns_ + "/" + key);
        if (it == Store().end()) {
            return default_value;
        }
        return it->second != "0";
    }

    void SetBool(const std::string& key, bool value) {
        Store()[ns_ + "/" + key] = value ? "1" : "0";
    }

    void EraseKey(const std::string& key) {
        Store().erase(ns_ + "/" + key);
    }

    void EraseAll() {
        const std::string prefix = ns_ + "/";
        auto& store = Store();
        for (auto it = store.begin(); it != store.end();) {
            it = (it->first.compare(0, prefix.size(), prefix) == 0) ? store.erase(it)
                                                                   : std::next(it);
        }
    }

private:
    static std::map<std::string, std::string>& Store() {
        static std::map<std::string, std::string> store;
        return store;
    }

    std::string ns_;
    bool read_write_;
};

#endif  // SETTINGS_H
