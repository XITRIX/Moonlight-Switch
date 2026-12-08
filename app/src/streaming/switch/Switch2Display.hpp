#pragma once
#ifdef __SWITCH2__
#include <cstdint>

// The refresh rate the console outputs now, 60 or 120 Hz, or 0 if VI2 doesn't say.
uint32_t switch2RefreshRate();
#endif
