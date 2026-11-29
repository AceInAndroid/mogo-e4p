// 宿主分区表替身；只提供恢复保护所需的元数据。/ Host partition metadata for the recovery guard only.
#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { ESP_PARTITION_TYPE_APP=0, ESP_PARTITION_TYPE_DATA=1, ESP_PARTITION_TYPE_ANY=255,
       ESP_PARTITION_SUBTYPE_DATA_OTA=0, ESP_PARTITION_SUBTYPE_DATA_PHY=1, ESP_PARTITION_SUBTYPE_APP_OTA_0=16,
       ESP_PARTITION_SUBTYPE_APP_OTA_1=17, ESP_PARTITION_SUBTYPE_DATA_FAT=129, ESP_PARTITION_SUBTYPE_DATA_NVS=2,
       ESP_PARTITION_SUBTYPE_ANY=255 };
typedef struct { const char *label; unsigned type,subtype,address,size; void *flash_chip; bool readonly,encrypted; } esp_partition_t;
typedef const esp_partition_t *esp_partition_iterator_t;
esp_partition_iterator_t esp_partition_find(unsigned type,unsigned subtype,const char *label);
esp_partition_iterator_t esp_partition_next(esp_partition_iterator_t it);
const esp_partition_t *esp_partition_get(esp_partition_iterator_t it);
void esp_partition_iterator_release(esp_partition_iterator_t it);
