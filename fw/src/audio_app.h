#pragma once

#include "esp_err.h"

/* Starts the full PTT/network/speaker pipeline once. Storage must be initialized.
 * On failure after tasks start, reboot: existing audio tasks have no stop API.
 */
esp_err_t audio_app_start(void);
