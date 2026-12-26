#pragma once

#include "esp_err.h"

#define ESP_RETURN_ON_FALSE(condition, error, tag, format, ...) \
    do {                                                        \
        (void)(tag);                                            \
        (void)(format);                                         \
        if (!(condition)) {                                     \
            return (error);                                     \
        }                                                       \
    } while (0)

#define ESP_RETURN_ON_ERROR(expression, tag, format, ...) \
    do {                                                  \
        (void)(tag);                                      \
        (void)(format);                                   \
        const esp_err_t _host_err = (expression);        \
        if (_host_err != ESP_OK) {                       \
            return _host_err;                             \
        }                                                 \
    } while (0)
