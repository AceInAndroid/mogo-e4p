/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdio.h>
#define ESP_LOGW(tag, ...) do { (void)(tag); if (0) fprintf(stderr, __VA_ARGS__); } while (0)
