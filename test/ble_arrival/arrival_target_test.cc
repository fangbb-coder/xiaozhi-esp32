/**
 * @file arrival_target_test.cc
 * @brief 信标目标（arrival_target.cc）的主机侧单元测试
 *
 * 这个模块以前只在上板后才发现问题，代价是「刷一次固件、跑一次现场」。
 * 这里把三类最容易把人坑掉的逻辑钉死在主机侧：
 *
 *   1. iBeacon 的 major/minor 是**大端**（网络字节序）。
 *      按小端读会把实测值 20000:933 读成 8270:42243 —— 绑定永远匹配不上，
 *      表现就是「信标明明在门口，固件就是不理人」。
 *   2. Serialize() 的输出必须能被自己的 Parse() 读回来。
 *      绑定写进 NVS，重启后读不回来 = 绑定凭空消失。
 *   3. AD 长度必须够 26 字节，否则读到的 major/minor 是越界的垃圾。
 *
 * 编译（项目 tools/w64devkit 里已带便携 GCC）：
 *   g++ -std=c++17 -Wall -Wextra -Werror -O2 \
 *       -I test/ble_arrival/stubs -I main/ble_arrival \
 *       test/ble_arrival/arrival_target_test.cc \
 *       main/ble_arrival/arrival_target.cc -o arrival_target_test.exe
 */

#include <cstdio>
#include <cstring>
#include <string>

#include "arrival_target.h"

using ble_arrival::BeaconTarget;
using ble_arrival::ParseIBeaconFromAdv;
using ble_arrival::TargetMode;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, ...)                                          \
    do {                                                          \
        g_checks++;                                               \
        if (!(cond)) {                                            \
            g_failures++;                                         \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);  \
            fprintf(stderr, __VA_ARGS__);                         \
            fprintf(stderr, "\n");                                \
        }                                                         \
    } while (0)

/* ------------------------------------------------------------------ */
/* 实测夹具：EW-BCN05L 信标                                           */
/* ------------------------------------------------------------------ */
/* 2026-11-30 实测：MAC D9:4B:54:01:1C:01，广播名 LJ01536，标准 iBeacon。
 * 厂商数据 = 4C 00 | 02 15 | UUID(16) | major | minor | tx
 * major 原始字节 4E 20 -> 大端 20000；minor 原始字节 03 A5 -> 大端 933；
 * tx = 0xC3 = 195。整帧 = flags(3 字节) + 厂商数据 AD 结构(27 字节)。 */
static const uint8_t kEwAdv[] = {
    0x02, 0x01, 0x06,
    0x1A, 0xFF, 0x4C, 0x00, 0x02, 0x15,
    0x01, 0x12, 0x23, 0x34, 0x45, 0x56, 0x67, 0x78, 0x89, 0x9A, 0xAB, 0xBC, 0xCD, 0xDE, 0xEF, 0xF0,
    0x4E, 0x20, 0x03, 0xA5, 0xC3,
};
static const size_t kEwAdvLen = sizeof(kEwAdv);

static const uint8_t kEwUuid[16] = {
    0x01, 0x12, 0x23, 0x34, 0x45, 0x56, 0x67, 0x78,
    0x89, 0x9A, 0xAB, 0xBC, 0xCD, 0xDE, 0xEF, 0xF0,
};
static const uint8_t kEwMac[6] = {0xD9, 0x4B, 0x54, 0x01, 0x1C, 0x01};

static const char* kUuidText = "01122334-4556-6778-899A-ABBCCDDEEFF0";

/* ------------------------------------------------------------------ */
/* 1. 从原始广播里解析 iBeacon                                        */
/* ------------------------------------------------------------------ */
static void test_parse_ibeacon_from_adv(void) {
    printf("- 从实测帧解析 iBeacon\n");

    uint8_t uuid[16] = {0};
    uint16_t major = 0;
    uint16_t minor = 0;
    CHECK(ParseIBeaconFromAdv(kEwAdv, kEwAdvLen, uuid, &major, &minor),
          "应能从实测帧解析出 iBeacon");
    CHECK(memcmp(uuid, kEwUuid, 16) == 0, "UUID 应为 %s", kUuidText);
    CHECK(major == 20000, "major 应按大端读出 20000，实际 %u", (unsigned)major);
    CHECK(minor == 933, "minor 应按大端读出 933，实际 %u", (unsigned)minor);

    /* 大端 / 小端两种解读互不相同，断言测的确实是大端那条路 */
    CHECK(major != 8270, "major 不应是小端解读值 8270");
    CHECK(minor != 42243, "minor 不应是小端解读值 42243");
}

/* 厂商数据落在扫描响应段：IDF 把 adv 段和 scan rsp 段连续放在同一个缓冲区里 */
static void test_parse_ibeacon_in_scan_rsp(void) {
    printf("- 厂商数据落在扫描响应段\n");

    uint8_t buf[64];
    size_t n = 0;
    buf[n++] = 0x02;
    buf[n++] = 0x01;
    buf[n++] = 0x06; /* adv 段只有 flags */
    memcpy(buf + n, kEwAdv + 3, kEwAdvLen - 3);
    n += kEwAdvLen - 3;

    uint8_t uuid[16] = {0};
    uint16_t major = 0;
    uint16_t minor = 0;
    CHECK(ParseIBeaconFromAdv(buf, n, uuid, &major, &minor),
          "厂商数据在 scan rsp 段也应能解析出来");
    CHECK(major == 20000 && minor == 933, "major/minor 应为 20000:933，实际 %u:%u",
          (unsigned)major, (unsigned)minor);
}

/* AD 长度不够：major/minor 会越界，必须拒绝而不是读出垃圾 */
static void test_parse_ibeacon_rejects_short_ad(void) {
    printf("- 拒绝长度不足的 AD 结构\n");

    uint8_t buf[sizeof(kEwAdv)];
    memcpy(buf, kEwAdv, sizeof(buf));

    uint8_t uuid[16] = {0};
    uint16_t major = 0;
    uint16_t minor = 0;

    /* AD 长度谎报成 25（少一字节就读不到完整的 major/minor） */
    buf[3] = 0x19;
    CHECK(!ParseIBeaconFromAdv(buf, sizeof(buf) - 1, uuid, &major, &minor),
          "AD 长度 25 时不应解析出 iBeacon");

    /* 真的截断一字节 */
    memcpy(buf, kEwAdv, sizeof(buf));
    CHECK(!ParseIBeaconFromAdv(buf, sizeof(buf) - 1, uuid, &major, &minor),
          "帧被截断时不应解析出 iBeacon");

    /* 空帧 */
    CHECK(!ParseIBeaconFromAdv(buf, 0, uuid, &major, &minor), "空帧不应解析出 iBeacon");
}

/* ------------------------------------------------------------------ */
/* 2. 文本解析                                                        */
/* ------------------------------------------------------------------ */
static void test_parse_mac(void) {
    printf("- 解析 MAC\n");

    BeaconTarget t;
    std::string err;
    CHECK(BeaconTarget::Parse("D9:4B:54:01:1C:01", &t, &err), "MAC 应能解析: %s", err.c_str());
    CHECK(t.mode == TargetMode::kMac, "模式应为 MAC");
    CHECK(memcmp(t.mac, kEwMac, 6) == 0, "MAC 字节应为 D9:4B:54:01:1C:01");
    CHECK(t.IsValid(), "MAC 目标应为有效");

    /* 冒号写法的末段也可能全是数字，必须先按 MAC 整体判定 */
    BeaconTarget t2;
    CHECK(BeaconTarget::Parse("D9:4B:54:01:1C:01", &t2, &err), "MAC 应能解析: %s", err.c_str());
    CHECK(t2.mode == TargetMode::kMac, "含数字末段的 MAC 不应被拆成 major/minor");
}

static void test_parse_mac_with_prefix(void) {
    printf("- 解析带 mac: 前缀的 MAC\n");

    BeaconTarget t;
    std::string err;
    CHECK(BeaconTarget::Parse("mac:D9:4B:54:01:1C:01", &t, &err),
          "带前缀的 MAC 应能解析: %s", err.c_str());
    CHECK(t.mode == TargetMode::kMac, "模式应为 MAC");
    CHECK(memcmp(t.mac, kEwMac, 6) == 0, "MAC 字节应正确");
}

static void test_parse_ibeacon(void) {
    printf("- 解析 iBeacon 绑定串\n");

    BeaconTarget t;
    std::string err;
    CHECK(BeaconTarget::Parse(std::string("ibeacon:") + kUuidText + ":20000:933", &t, &err),
          "带前缀的 iBeacon 应能解析: %s", err.c_str());
    CHECK(t.mode == TargetMode::kIBeacon, "模式应为 iBeacon");
    CHECK(memcmp(t.uuid, kEwUuid, 16) == 0, "UUID 应为 %s", kUuidText);
    CHECK(t.major_valid && t.major == 20000, "major 应为 20000");
    CHECK(t.minor_valid && t.minor == 933, "minor 应为 933");

    /* 不带前缀也要能解析 */
    BeaconTarget t2;
    CHECK(BeaconTarget::Parse(std::string(kUuidText) + ":20000:933", &t2, &err),
          "不带前缀的 iBeacon 应能解析: %s", err.c_str());
    CHECK(t2.mode == TargetMode::kIBeacon && t2.major == 20000 && t2.minor == 933,
          "不带前缀时应解析出同样的 major:minor");

    /* 十六进制 major/minor */
    BeaconTarget t3;
    CHECK(BeaconTarget::Parse(std::string(kUuidText) + ":0x4E20:0x03A5", &t3, &err),
          "十六进制 major/minor 应能解析: %s", err.c_str());
    CHECK(t3.major == 20000 && t3.minor == 933, "十六进制应解析为 20000:933");
}

static void test_parse_ibeacon_uuid_only(void) {
    printf("- 解析裸 UUID 绑定\n");

    BeaconTarget t;
    std::string err;
    CHECK(BeaconTarget::Parse(kUuidText, &t, &err), "裸 UUID 应能解析: %s", err.c_str());
    CHECK(t.mode == TargetMode::kIBeacon, "模式应为 iBeacon");
    CHECK(!t.major_valid, "裸 UUID 不应把 major 标成有效");
    CHECK(!t.minor_valid, "裸 UUID 不应把 minor 标成有效");
}

static void test_parse_rejects_garbage(void) {
    printf("- 拒绝非法输入\n");

    BeaconTarget t;
    std::string err;
    CHECK(!BeaconTarget::Parse("", &t, &err), "空串应被拒绝");
    CHECK(!BeaconTarget::Parse("hello world", &t, &err), "非十六进制应被拒绝");
    CHECK(!BeaconTarget::Parse(std::string(kUuidText) + ":notanumber", &t, &err),
          "非法 major 应被拒绝");
    CHECK(!BeaconTarget::Parse(std::string(kUuidText) + ":20000:933:extra", &t, &err),
          "多余分段应被拒绝");
    CHECK(!BeaconTarget::Parse("ZZ:ZZ:ZZ:ZZ:ZZ:ZZ", &t, &err), "非十六进制 MAC 应被拒绝");
}

/* ------------------------------------------------------------------ */
/* 3. 序列化 <-> 解析 往返                                           */
/* ------------------------------------------------------------------ */
static void test_roundtrip_mac(void) {
    printf("- MAC 序列化往返\n");

    BeaconTarget t;
    std::string err;
    CHECK(BeaconTarget::Parse("mac:D9:4B:54:01:1C:01", &t, &err), "前置条件: %s", err.c_str());

    std::string s = t.Serialize();
    CHECK(s == "mac:D9:4B:54:01:1C:01", "MAC 序列化应为 mac:D9:4B:54:01:1C:01，实际 %s",
          s.c_str());

    BeaconTarget back;
    std::string err2;
    CHECK(BeaconTarget::Parse(s, &back, &err2), "序列化结果必须能被自己读回来: %s", err2.c_str());
    CHECK(back.mode == TargetMode::kMac, "往返后模式应仍为 MAC");
    CHECK(memcmp(back.mac, t.mac, 6) == 0, "往返后 MAC 应一致");
}

static void test_roundtrip_ibeacon(void) {
    printf("- iBeacon 序列化往返\n");

    BeaconTarget t;
    std::string err;
    CHECK(BeaconTarget::Parse(std::string("ibeacon:") + kUuidText + ":20000:933", &t, &err),
          "前置条件: %s", err.c_str());

    std::string s = t.Serialize();
    BeaconTarget back;
    std::string err2;
    CHECK(BeaconTarget::Parse(s, &back, &err2), "序列化结果必须能被自己读回来: %s", err2.c_str());
    CHECK(back.mode == TargetMode::kIBeacon, "往返后模式应仍为 iBeacon");
    CHECK(memcmp(back.uuid, t.uuid, 16) == 0, "往返后 UUID 应一致");
    CHECK(back.major_valid && back.major == 20000, "往返后 major 应仍为 20000");
    CHECK(back.minor_valid && back.minor == 933, "往返后 minor 应仍为 933");
}

static void test_roundtrip_ibeacon_uuid_only(void) {
    printf("- 裸 UUID 序列化往返\n");

    BeaconTarget t;
    std::string err;
    CHECK(BeaconTarget::Parse(kUuidText, &t, &err), "前置条件: %s", err.c_str());

    std::string s = t.Serialize();
    /* 没限定 major/minor 就不能写成 ":0:0"，否则读回来变成「只认 major=0 的信标」 */
    CHECK(s.find(":0:0") == std::string::npos, "裸 UUID 序列化不得带 :0:0，实际 %s",
          s.c_str());

    BeaconTarget back;
    std::string err2;
    CHECK(BeaconTarget::Parse(s, &back, &err2), "序列化结果必须能被自己读回来: %s", err2.c_str());
    CHECK(back.mode == TargetMode::kIBeacon, "往返后模式应仍为 iBeacon");
    CHECK(!back.major_valid && !back.minor_valid, "往返后 major/minor 仍应无效");
}

/* ------------------------------------------------------------------ */
/* 4. 匹配                                                            */
/* ------------------------------------------------------------------ */
static void test_matches(void) {
    printf("- 匹配实测帧\n");

    BeaconTarget t;
    std::string err;

    /* iBeacon 绑定（按大端值绑定）必须命中 */
    CHECK(BeaconTarget::Parse(std::string("ibeacon:") + kUuidText + ":20000:933", &t, &err),
          "前置条件: %s", err.c_str());
    CHECK(t.Matches(kEwMac, kEwAdv, kEwAdvLen, false), "实测帧应命中 iBeacon 绑定");

    /* 按小端误解值绑定必须匹配不上 —— 这正是修复前的现场症状 */
    BeaconTarget le;
    CHECK(BeaconTarget::Parse(std::string("ibeacon:") + kUuidText + ":8270:42243", &le, &err),
          "前置条件: %s", err.c_str());
    CHECK(!le.Matches(kEwMac, kEwAdv, kEwAdvLen, false), "小端解读出的绑定值不应命中");

    /* 裸 UUID 绑定应命中任意 major/minor 的同 UUID 信标 */
    BeaconTarget uuid_only;
    CHECK(BeaconTarget::Parse(kUuidText, &uuid_only, &err), "前置条件: %s", err.c_str());
    CHECK(uuid_only.Matches(kEwMac, kEwAdv, kEwAdvLen, false), "裸 UUID 绑定应命中");

    /* MAC 绑定 */
    BeaconTarget mac;
    CHECK(BeaconTarget::Parse("mac:D9:4B:54:01:1C:01", &mac, &err), "前置条件: %s", err.c_str());
    CHECK(mac.Matches(kEwMac, kEwAdv, kEwAdvLen, false), "MAC 绑定应命中");

    /* 别的信标不能命中 */
    const uint8_t other_mac[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    CHECK(!mac.Matches(other_mac, kEwAdv, kEwAdvLen, false), "非目标 MAC 不应命中");

    /* 同 UUID 但 major 不同 → 限定了 major 就不该命中 */
    BeaconTarget wrong_major;
    CHECK(BeaconTarget::Parse(std::string("ibeacon:") + kUuidText + ":1:1", &wrong_major, &err),
          "前置条件: %s", err.c_str());
    CHECK(!wrong_major.Matches(kEwMac, kEwAdv, kEwAdvLen, false), "major 不符不应命中");
}

/* ------------------------------------------------------------------ */
/* 5. NVS 持久化往返                                                 */
/* ------------------------------------------------------------------ */
static void test_nvs_roundtrip(void) {
    printf("- NVS 持久化往返\n");

    BeaconTarget t;
    std::string err;

    /* iBeacon */
    CHECK(BeaconTarget::Parse(std::string("ibeacon:") + kUuidText + ":20000:933", &t, &err),
          "前置条件: %s", err.c_str());
    CHECK(BeaconTarget::Save(t), "写入 NVS 应成功");

    BeaconTarget loaded;
    CHECK(BeaconTarget::Load(&loaded), "NVS 里的绑定应能读回来");
    CHECK(loaded.mode == TargetMode::kIBeacon, "读回后模式应为 iBeacon");
    CHECK(memcmp(loaded.uuid, t.uuid, 16) == 0, "读回后 UUID 应一致");
    CHECK(loaded.major_valid && loaded.major == 20000, "读回后 major 应为 20000");
    CHECK(loaded.minor_valid && loaded.minor == 933, "读回后 minor 应为 933");

    /* MAC */
    BeaconTarget m;
    CHECK(BeaconTarget::Parse("mac:D9:4B:54:01:1C:01", &m, &err), "前置条件: %s", err.c_str());
    CHECK(BeaconTarget::Save(m), "写入 NVS 应成功");

    BeaconTarget loaded_mac;
    CHECK(BeaconTarget::Load(&loaded_mac), "NVS 里的 MAC 绑定应能读回来");
    CHECK(loaded_mac.mode == TargetMode::kMac, "读回后模式应为 MAC");
    CHECK(memcmp(loaded_mac.mac, m.mac, 6) == 0, "读回后 MAC 应一致");

    /* 清除 */
    BeaconTarget::Clear();
    BeaconTarget none;
    CHECK(!BeaconTarget::Load(&none), "清除后不应再读到绑定");
}

int main() {
    printf("== arrival_target 单元测试 ==\n");

    test_parse_ibeacon_from_adv();
    test_parse_ibeacon_in_scan_rsp();
    test_parse_ibeacon_rejects_short_ad();
    test_parse_mac();
    test_parse_mac_with_prefix();
    test_parse_ibeacon();
    test_parse_ibeacon_uuid_only();
    test_parse_rejects_garbage();
    test_roundtrip_mac();
    test_roundtrip_ibeacon();
    test_roundtrip_ibeacon_uuid_only();
    test_matches();
    test_nvs_roundtrip();

    printf("\n断言 %d 条，失败 %d 条\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
