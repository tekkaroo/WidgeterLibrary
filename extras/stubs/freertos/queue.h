#pragma once
#include "FreeRTOS.h"
QueueHandle_t xQueueCreate(int, int); int xQueueSend(QueueHandle_t, const void*, uint32_t); int xQueueReceive(QueueHandle_t, void*, uint32_t);
