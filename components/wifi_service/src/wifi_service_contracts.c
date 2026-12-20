/*
 * Contract-only translation unit.
 *
 * Functional Wi-Fi lifecycle and driver integration are intentionally deferred
 * to the implementation gate. Including the public header here keeps the
 * contract compile-checked by the firmware build without providing a partial
 * driver implementation.
 */
#include "wifi_service/wifi_service.h"
