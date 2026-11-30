/**
 * @file arrival_target.cc
 * @brief 信标目标：解析 / 持久化 / 匹配
 */

#include "arrival_target.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <vector>

#include "esp_log.h"
#include "settings.h"

namespace ble_arrival {

static const char* TAG = "BleArrivalTarget";

namespace {

constexpr const char* kNvsNamespace = "ble_arrival";
constexpr const char* kNvsKeyTarget = "target";

int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string Trim(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) b++;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) e--;
    return s.substr(b, e - b);
}

/** 去掉大小写无关的前缀（例如 "mac:" / "ibeacon:"），成功返回 true */
bool StripPrefix(const std::string& s, const char* prefix, std::string* out) {
    size_t n = strlen(prefix);
    if (s.size() <= n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    *out = Trim(s.substr(n));
    return true;
}

/** 解析 "AA:BB:CC:DD:EE:FF" 或 "AABBCCDDEEFF" */
bool ParseMac(const std::string& text, uint8_t out[6]) {
    std::string hex;
    for (char c : text) {
        if (c == ':' || c == '-' || c == '.') {
            continue;
        }
        if (HexVal(c) < 0) {
            return false;
        }
        hex.push_back(c);
    }
    if (hex.size() != 12) {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        out[i] = static_cast<uint8_t>((HexVal(hex[i * 2]) << 4) | HexVal(hex[i * 2 + 1]));
    }
    return true;
}

/** 解析 UUID（32 位十六进制，可带连字符） */
bool ParseUuid(const std::string& text, uint8_t out[16]) {
    std::string hex;
    for (char c : text) {
        if (c == '-') {
            continue;
        }
        if (HexVal(c) < 0) {
            return false;
        }
        hex.push_back(c);
    }
    if (hex.size() != 32) {
        return false;
    }
    for (int i = 0; i < 16; i++) {
        out[i] = static_cast<uint8_t>((HexVal(hex[i * 2]) << 4) | HexVal(hex[i * 2 + 1]));
    }
    return true;
}

/** 解析 16 位无符号整数，支持十进制与 0x 前缀 */
bool ParseU16(const std::string& text, uint16_t* out) {
    std::string s = Trim(text);
    if (s.empty()) {
        return false;
    }
    int base = 10;
    size_t start = 0;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        start = 2;
    }
    unsigned long value = 0;
    for (size_t i = start; i < s.size(); i++) {
        int digit;
        if (base == 16) {
            digit = HexVal(s[i]);
        } else {
            digit = (s[i] >= '0' && s[i] <= '9') ? s[i] - '0' : -1;
        }
        if (digit < 0) {
            return false;
        }
        value = value * static_cast<unsigned long>(base) + static_cast<unsigned long>(digit);
        if (value > 0xFFFF) {
            return false;
        }
    }
    *out = static_cast<uint16_t>(value);
    return true;
}

}  // namespace

std::string FormatMac(const uint8_t mac[6]) {
    char buf[18];
    snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);
    return std::string(buf);
}

std::string FormatUuid(const uint8_t uuid[16]) {
    char buf[37];
    snprintf(buf, sizeof(buf), "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
             uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5], uuid[6], uuid[7], uuid[8], uuid[9],
             uuid[10], uuid[11], uuid[12], uuid[13], uuid[14], uuid[15]);
    return std::string(buf);
}

bool BeaconTarget::IsValid() const {
    if (mode == TargetMode::kMac) {
        for (int i = 0; i < 6; i++) {
            if (mac[i] != 0) {
                return true;
            }
        }
        return false;
    }
    if (mode == TargetMode::kIBeacon) {
        for (int i = 0; i < 16; i++) {
            if (uuid[i] != 0) {
                return true;
            }
        }
        return false;
    }
    return false;
}

std::string BeaconTarget::Describe() const {
    switch (mode) {
        case TargetMode::kMac:
            return "MAC " + FormatMac(mac);
        case TargetMode::kIBeacon: {
            std::string s = "iBeacon " + FormatUuid(uuid);
            if (major_valid) {
                s += " major=" + std::to_string(major);
            }
            if (minor_valid) {
                s += " minor=" + std::to_string(minor);
            }
            return s;
        }
        default:
            return "未绑定";
    }
}

std::string BeaconTarget::Serialize() const {
    switch (mode) {
        case TargetMode::kMac:
            return "mac:" + FormatMac(mac);
        case TargetMode::kIBeacon: {
            std::string s = "ibeacon:" + FormatUuid(uuid);
            /* major/minor 没被限定时**绝不能**写成 ":0:0"：
             * 读回来会变成 major_valid=true、major=0，于是只在 major 恰好等于 0 的
             * 信标上才匹配得上 —— 绑定一个裸 UUID 反而永远不触发。
             * 只写实际限定过的字段，Parse 才能 1:1 还原语义。 */
            if (major_valid) {
                s += ":" + std::to_string(major);
            }
            if (minor_valid) {
                if (!major_valid) {
                    s += ":0";
                }
                s += ":" + std::to_string(minor);
            }
            return s;
        }
        default:
            return "";
    }
}

bool BeaconTarget::Parse(const std::string& text, BeaconTarget* out, std::string* error) {
    if (out == nullptr) {
        return false;
    }
    std::string input = Trim(text);
    if (input.empty()) {
        if (error) *error = "输入为空";
        return false;
    }

    // Serialize() 写进 NVS 的串带 "mac:" / "ibeacon:" 前缀，读回来必须还能认出来，
    // 否则重启后绑定直接丢失（表现为 Web 上绑好了，重启又变成未绑定）。
    std::string body = input;
    std::string stripped;
    if (StripPrefix(body, "ibeacon:", &stripped)) {
        body = stripped;
    } else if (StripPrefix(body, "mac:", &stripped)) {
        body = stripped;
    }

    BeaconTarget result;

    // 先按 MAC 判定：去掉分隔符后正好 12 个十六进制字符。
    // 必须在拆 major/minor 之前做 —— MAC 末段也可能全是数字（如 D9:4B:54:01:1C:01），
    // 先按冒号拆后缀会把 MAC 拆坏。
    std::string digits;
    bool mac_shape = true;
    for (char c : body) {
        if (c == ':' || c == '-' || c == '.') {
            continue;
        }
        if (HexVal(c) < 0) {
            mac_shape = false;
            break;
        }
        digits.push_back(c);
    }
    if (mac_shape && digits.size() == 12) {
        uint8_t mac[6] = {0};
        if (ParseMac(body, mac)) {
            result.mode = TargetMode::kMac;
            memcpy(result.mac, mac, 6);
            *out = result;
            return true;
        }
    }

    // 再按 iBeacon 解析：UUID / UUID:major / UUID:major:minor（按冒号分段）。
    std::vector<std::string> parts;
    {
        std::string current;
        for (char c : body) {
            if (c == ':') {
                parts.push_back(current);
                current.clear();
                continue;
            }
            current.push_back(c);
        }
        parts.push_back(current);
    }
    if (parts.size() > 3) {
        if (error) {
            *error = "无法识别的格式。支持 AA:BB:CC:DD:EE:FF 或 UUID[:major:minor]";
        }
        return false;
    }

    uint8_t uuid[16] = {0};
    if (!ParseUuid(parts[0], uuid)) {
        if (error) {
            *error = "无法识别的格式。支持 AA:BB:CC:DD:EE:FF 或 UUID[:major:minor]";
        }
        return false;
    }
    result.mode = TargetMode::kIBeacon;
    memcpy(result.uuid, uuid, 16);

    if (parts.size() >= 2 && !parts[1].empty()) {
        if (!ParseU16(parts[1], &result.major)) {
            if (error) *error = "major 不是合法的数字";
            return false;
        }
        result.major_valid = true;
    }
    if (parts.size() == 3 && !parts[2].empty()) {
        if (!ParseU16(parts[2], &result.minor)) {
            if (error) *error = "minor 不是合法的数字";
            return false;
        }
        result.minor_valid = true;
    }

    *out = result;
    return true;
}

bool BeaconTarget::Load(BeaconTarget* out) {
    if (out == nullptr) {
        return false;
    }
    Settings settings(kNvsNamespace, false);
    std::string raw = settings.GetString(kNvsKeyTarget, "");
    if (raw.empty()) {
        return false;
    }
    BeaconTarget parsed;
    std::string err;
    if (!Parse(raw, &parsed, &err)) {
        ESP_LOGW(TAG, "NVS 中的绑定内容无法解析: %s", err.c_str());
        return false;
    }
    *out = parsed;
    return true;
}

bool BeaconTarget::Save(const BeaconTarget& target) {
    if (!target.IsValid()) {
        return Clear();
    }
    Settings settings(kNvsNamespace, true);
    settings.SetString(kNvsKeyTarget, target.Serialize());
    ESP_LOGI(TAG, "已保存绑定: %s", target.Describe().c_str());
    return true;
}

bool BeaconTarget::Clear() {
    Settings settings(kNvsNamespace, true);
    settings.EraseKey(kNvsKeyTarget);
    ESP_LOGI(TAG, "已清除绑定");
    return true;
}

bool BeaconTarget::MatchesAddress(const uint8_t addr[6]) const {
    if (mode != TargetMode::kMac || addr == nullptr) {
        return false;
    }
    return memcmp(mac, addr, 6) == 0;
}

bool ParseIBeaconFromAdv(const uint8_t* adv, size_t adv_len, uint8_t uuid[16], uint16_t* major,
                         uint16_t* minor) {
    if (adv == nullptr || adv_len < 11) {
        return false;
    }
    size_t offset = 0;
    while (offset < adv_len) {
        uint8_t len = adv[offset];
        if (len == 0) {
            break;
        }
        // AD 结构: [len][type][payload...]，len 包含 type 本身
        if (offset + 1 + len > adv_len) {
            break;
        }
        uint8_t type = adv[offset + 1];
        // 厂商自定义数据(0xFF) 承载 iBeacon 时，AD 长度是 26：
        //   1(type) + 2(company) + 2(02 15) + 16(uuid) + 2(major) + 2(minor) + 1(tx)
        // 少一字节就读不到完整的 major/minor。
        if (type == 0xFF && len >= 26) {
            const uint8_t* payload = adv + offset + 2;
            uint16_t company = static_cast<uint16_t>(payload[0] | (payload[1] << 8));
            if (company == 0x004C && payload[2] == 0x02 && payload[3] == 0x15) {
                if (uuid != nullptr) {
                    memcpy(uuid, payload + 4, 16);
                }
                if (major != nullptr) {
                    // iBeacon 规范规定 major/minor 用大端（网络字节序）。
                    // 按小端读会把 20000:933 读成 8270:42243，绑定永远匹配不上。
                    *major = static_cast<uint16_t>((payload[20] << 8) | payload[21]);
                }
                if (minor != nullptr) {
                    *minor = static_cast<uint16_t>((payload[22] << 8) | payload[23]);
                }
                return true;
            }
        }
        offset += 1 + len;
    }
    return false;
}

bool BeaconTarget::MatchesIBeacon(const uint8_t* adv, size_t adv_len) const {
    if (mode != TargetMode::kIBeacon) {
        return false;
    }
    uint8_t uuid[16] = {0};
    uint16_t major = 0;
    uint16_t minor = 0;
    if (!ParseIBeaconFromAdv(adv, adv_len, uuid, &major, &minor)) {
        return false;
    }
    if (memcmp(uuid, this->uuid, 16) != 0) {
        return false;
    }
    if (major_valid && major != this->major) {
        return false;
    }
    if (minor_valid && minor != this->minor) {
        return false;
    }
    return true;
}

bool BeaconTarget::Matches(const uint8_t addr[6], const uint8_t* adv, size_t adv_len,
                            bool allow_address_fallback) const {
    if (!IsValid()) {
        return false;
    }
    if (mode == TargetMode::kMac) {
        return MatchesAddress(addr);
    }
    if (MatchesIBeacon(adv, adv_len)) {
        return true;
    }
    if (allow_address_fallback && MatchesAddress(addr)) {
        return true;
    }
    return false;
}

}  // namespace ble_arrival
