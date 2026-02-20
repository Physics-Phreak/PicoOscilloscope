#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/adc.h"
#include "hardware/dma.h"
#include "tusb.h"


uint8_t adc_buffer[2048];
bool drdy = false;

void transmit_data(uint8_t* data, uint32_t count) {
    if (tud_cdc_connected()) {
        uint32_t total_bytes = count * sizeof(uint8_t);
        
        while (total_bytes) {
            uint32_t space = tud_cdc_write_available();
            if (space == 0) continue;

            uint32_t to_write = (total_bytes < space) ? total_bytes : space;

            tud_cdc_write(data, to_write);
            tud_cdc_write_flush();

            data += to_write;
            total_bytes -= to_write;
        }
    }
}

void core_one_process_handler() {
    static uint8_t placeholderData = 0;  
    static uint8_t* bufferPtr = adc_buffer;

    while(1) {
        *bufferPtr = placeholderData++;
        bufferPtr++;

        if (bufferPtr == adc_buffer + (sizeof(adc_buffer)/2)) {
            drdy = true;
        }
        if (bufferPtr == adc_buffer + sizeof(adc_buffer)) {
            drdy = true;
            bufferPtr = adc_buffer;
        }

        sleep_us(10); //Almost 100kHz 
    }
}

int main() {
    stdio_init_all();

    multicore_launch_core1(core_one_process_handler);

    uint8_t* data = adc_buffer;

    while (true) {
        tud_task();
        if (drdy) {
            drdy = false;
            transmit_data(data, sizeof(adc_buffer)/2);
            if (data == adc_buffer) {
                data = adc_buffer + (sizeof(adc_buffer)/2);
            } else {
                data = adc_buffer;
            }
        }
    }
}