#pragma once
#include <stdint.h>
int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack, void *data, unsigned priority, void *handle);
void vTaskDelete(void *task);
void vTaskDelay(unsigned ms);
