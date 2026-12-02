// Host-test stub for Arduino core headers. The production code paths we
// exercise on the host are pure functions; none of them call Arduino APIs.
#pragma once

#include <cstdint>
#include <cmath>
#include <cstring>
#include <cstdlib>

// Minimal GPIO names referenced by gps.h (constexpr pin definitions).
enum gpio_num_t {
	GPIO_NUM_0 = 0,
	GPIO_NUM_1 = 1,
	GPIO_NUM_2 = 2,
	GPIO_NUM_15 = 15,
	GPIO_NUM_16 = 16,
};

// The sketch now vendors the REAL TinyGPS++ 1.1.0 (sketch-root TinyGPS++.h),
// which shadows the older stub header TinyGPSPlus.h. The real header inlines
// age() calls to millis(), so the host needs a definition to compile/link.
inline uint32_t millis() { return 0; }
