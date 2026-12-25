#ifndef ARC_ADC_H
#define ARC_ADC_H

#include <arc/types.h>

/*
 * Analog input (12-bit, 0..3.3 V range). Implemented per SoC (soc/<chip>/src/adc.c).
 * ESP32: ADC1 on GPIO36, GPIO39, GPIO34, GPIO35 (input-only pads, ideal for sensors).
 */
bool arc_adc_pin_valid(uint32_t gpio);
/* One conversion. ARC_E_INVAL for an unsupported pin, ARC_E_TIMEOUT if the converter never finishes. */
arc_status_t arc_adc_read_raw(uint32_t gpio, uint32_t *raw);

#endif /* ARC_ADC_H */
