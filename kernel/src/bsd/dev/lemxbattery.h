/* the battery as last measured (lemxtouch_hw.c), for LEMXBattery.cpp */
struct lemx_battery_state { int percent, millivolts, milliamps, celsius, present, cable, charging, full; unsigned number; };
extern struct lemx_battery_state lemx_battery;
