#pragma once

enum { CLK_PIN = 16 };
/* B0 to B5 in DAC order, not the physical M5-Bus order. */
static const int data_gpio[6] = {2, 47, 3, 48, 4, 45};
static const int bus_pin[6] = {21, 23, 19, 22, 20, 8};
