#include <Arduino.h>
#include "can_bus.h"
#include "gps.h"
#include "rc_ble.h"
#include "oil_sensor.h" // 可选外接机油压力/温度传感器，默认关闭（ENABLE_OIL_SENSOR=0）
#include "can_tasks.h"
#include "gps_tasks.h"
#include "rc_ble_tasks.h"

void setup() {
	initCanBus();
	initGps();
	initRaceChronoBle();

	startCanTasks(0);
	startGpsTasks(1);
#if ENABLE_OIL_SENSOR
	startOilSensorTasks();
#endif
	startRaceChronoTasks();
}

void loop() { /* DO NOTHING */ }
