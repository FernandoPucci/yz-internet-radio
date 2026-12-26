#include "station_factory.h"

#include <string.h>

static const station_t s_factory_stations[] = {
    {
        .id = 0x0000000000000001ULL,
        .name = "Rádio Boa Nova",
        .stream_url =
            "https://8592.brasilstream.com.br/stream?rand=sPYg",
        .source_url = "",
        .country_code = "",
        .country = "",
        .language = "",
        .tags = {{0}},
        .codec = "",
        .bitrate_bps = 0U,
        .delivery = STATION_DELIVERY_UNKNOWN,
        .source = STATION_SOURCE_FACTORY,
        .provider_id = "",
        .favorite = true,
    },
};

size_t station_factory_count(void)
{
    return sizeof(s_factory_stations) / sizeof(s_factory_stations[0]);
}

void station_factory_get(size_t index, station_t *station)
{
    if (station == NULL || index >= station_factory_count()) {
        return;
    }
    *station = s_factory_stations[index];
}
