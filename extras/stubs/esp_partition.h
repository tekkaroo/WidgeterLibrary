#pragma once
#include <stdint.h>
#include <stddef.h>
typedef int esp_err_t; enum { ESP_OK = 0 };
typedef enum { ESP_PARTITION_TYPE_DATA = 1 } esp_partition_type_t; typedef int esp_partition_subtype_t;
struct esp_partition_t { int dummy; };
const esp_partition_t* esp_partition_find_first(esp_partition_type_t, esp_partition_subtype_t, const char*);
esp_err_t esp_partition_read(const esp_partition_t*, size_t, void*, size_t);
