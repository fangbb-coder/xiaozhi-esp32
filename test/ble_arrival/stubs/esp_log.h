#ifndef ESP_LOG_H
#define ESP_LOG_H

/* 主机侧测试用的 esp_log.h 桩件：把固件日志原样打到 stderr。 */

#include <cstdio>

#define ESP_LOGE(tag, fmt, ...) fprintf(stderr, "[E][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) fprintf(stderr, "[W][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) fprintf(stderr, "[I][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) fprintf(stderr, "[D][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGV(tag, fmt, ...) fprintf(stderr, "[V][%s] " fmt "\n", tag, ##__VA_ARGS__)

#endif  // ESP_LOG_H
