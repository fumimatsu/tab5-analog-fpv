#pragma once
/* Unit tests run the receiver's production window exchange on the host. */
#ifdef ESP_PLATFORM
#error "Host fixtures must never be on a device include path"
#endif
#define IRAM_ATTR
