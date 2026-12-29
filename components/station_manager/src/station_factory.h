#pragma once

#include "station_manager/station_model.h"

#include <stddef.h>

size_t station_factory_count(void);
void station_factory_get(size_t index, station_t *station);
