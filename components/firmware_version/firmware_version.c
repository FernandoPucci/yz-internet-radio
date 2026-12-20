#include "firmware_version.h"

#include "firmware_version_generated.h"

const char *firmware_version_get(void)
{
    return FIRMWARE_VERSION_IDENTIFIER;
}

const char *firmware_version_build_mode_get(void)
{
    return FIRMWARE_VERSION_BUILD_MODE;
}

bool firmware_version_is_official(void)
{
    return FIRMWARE_VERSION_IS_OFFICIAL != 0;
}

const char *firmware_version_source_commit_get(void)
{
    return FIRMWARE_VERSION_SOURCE_COMMIT;
}

const char *firmware_version_build_utc_get(void)
{
    return FIRMWARE_VERSION_BUILD_UTC;
}
