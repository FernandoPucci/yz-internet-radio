#pragma once

#include "display_platform.h"
#include "encoder_driver.h"
#include "esp_err.h"

esp_err_t encoder_test_ui_start(display_platform_t *display);
void encoder_test_ui_handle_event(const encoder_event_t *event);
