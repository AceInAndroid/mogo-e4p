/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include "esp_err.h"

typedef struct { int bclk, ws, dout, uart_tx, uart_rx; } board_audio_pins_t;
bool board_audio_pins(board_audio_pins_t *pins);
esp_err_t board_audio_amplifier(bool enabled);
