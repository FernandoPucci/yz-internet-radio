#pragma once

#include <stdbool.h>

/**
 * Return the build identifier embedded in the firmware.
 *
 * The returned string remains valid for the complete firmware lifetime and
 * follows HASH7-YYYYMMDD-HHmmssSSS.
 */
const char *firmware_version_get(void);

/**
 * Return the metadata source mode used to generate the build identifier.
 *
 * Possible values are "github-actions-official", "github-actions-validation"
 * and "local-development".
 */
const char *firmware_version_build_mode_get(void);

/**
 * Return whether the build was generated as an official GitHub Actions build.
 */
bool firmware_version_is_official(void);

/**
 * Return the full source commit used to generate the firmware.
 */
const char *firmware_version_source_commit_get(void);

/**
 * Return the build timestamp formatted as UTC text.
 */
const char *firmware_version_build_utc_get(void);
