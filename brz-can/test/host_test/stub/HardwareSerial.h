// Host-test stub: HardwareSerial is only referenced (extern), never used by
// the pure encoding functions under test.
#pragma once

class HardwareSerial {
public:
	HardwareSerial(int uart) { (void)uart; }
};
