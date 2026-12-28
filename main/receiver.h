#pragma once

#include "esp_err.h"
#include "meter.h"

#include "pins.h"

esp_err_t receiver_inputs(void);
esp_err_t receiver_init(void);
bool receiver_clock_probe(void);
bool receiver_start(int step);
bool receiver_poll(rx_report_t *report);
void receiver_cancel(void);
