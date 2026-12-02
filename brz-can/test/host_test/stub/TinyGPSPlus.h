// Host-test stub for TinyGPSPlus.
// Provides only the types referenced by the production headers; the real
// library never runs on the host. Keep the Quality enum values identical to
// the upstream TinyGPSPlus library.
#pragma once

#include <cstdint>

class TinyGPSLocation {
public:
	enum Quality {
		Invalid = '0',
		GPS = '1',
		DGPS = '2',
		PPS = '3',
		RTK = '4',
		FloatRTK = '5',
		Estimated = '6',
		Manual = '7',
		Simulated = '8',
	};
};

class TinyGPSCustom {
public:
	TinyGPSCustom() = default;
};

class TinyGPSPlus {
public:
	TinyGPSPlus() = default;
};
