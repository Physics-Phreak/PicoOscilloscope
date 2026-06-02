/*
List of requirements: (to turn this into a companion library for the extention board)
1. ADC Sampling must be made deterministic, with an adjustable sampling rate (use PIO)
2. Wave generator must be made more flexible, with pwm config and pre-definied parameterized wavforms,
    also understand how to properly tune the RC filter to get best output
3. FFT and other transforms must be implemented
4. See if improvements can be made to the data transmission
5. Sort out efficient multicore processing
6. Improve the GUI (vibe-code it fully)
7. audio processing functions for the extention boards
8. find a way to package it as a proper library, with API and documentation, and push to github
*/

#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/adc.h"
#include "hardware/dma.h"
#include "hardware/pwm.h"
#include "tusb.h"

#define ADC_PIN 26
#define PWM_PIN 15

#define ADC_BUFFER_SIZE 2048 // copying over buffer will take (max) 10*N clock cycles [must be less than sampling time] 

#define ADCCKL 48000000.0 // ADC clock frequency (48 MHz)
#define Fs 100000.0 // 100kHz sampling rate, 10uS between samples

uint8_t adc_buffer[ADC_BUFFER_SIZE]; // ADC Always gives 16 bit data, with only the least significant 8 bits being used
uint8_t* adc_buffer_start = adc_buffer;
uint8_t usb_buffer[ADC_BUFFER_SIZE];

bool drdy = false;

void dac_output_fixed(float value) {    
    // PWM initialization
    gpio_set_function(PWM_PIN, GPIO_FUNC_PWM);
    uint slice_num = pwm_gpio_to_slice_num(PWM_PIN);
    pwm_config config = pwm_get_default_config();
    pwm_config_set_clkdiv(&config, 1250.0f); // 125 MHz / 1250 = 100 kHz
    pwm_config_set_wrap(&config, 999); // 1 MHz / 1000 = 100 Hz
    pwm_init(slice_num, &config, true);
    
    uint16_t level_val = (uint16_t)(value/3.3f * 1000.0f); // Scale value to 0-1000 range

    // Later modify to have configurable frequency, and separate config function
    
    pwm_set_gpio_level(PWM_PIN, level_val); // 50% duty cycle
}

void transmit_data(uint8_t* data, uint32_t count) {
    if (tud_cdc_connected()) {
        while (count) {
            uint32_t space = tud_cdc_write_available();
            if (space == 0) continue;

            uint32_t to_write = (count < space) ? count : space;

            tud_cdc_write(data, to_write);
            tud_cdc_write_flush();

            data += to_write;
            count -= to_write;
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

void core1_task() {
    float value = 1.67f;
    int inc = 0.1f;
    while (1) {
        value += inc;
        if (value > 1.97f || value < 1.27f) inc = -inc;
        dac_output_fixed(value);
        sleep_ms(100);
    }
}

int main() {
    stdio_init_all();

    // ADC initialization
    adc_gpio_init(ADC_PIN); // ADC0 on GPIO26
    adc_init();
    adc_select_input(0);
    adc_fifo_setup(
        true,   // Write each completed conversion to the FIFO
        true,   // Enable DMA requests
        1,      // Send DMA request for every 1 sample
        false,  // Disable MSB as error bit
        true    // Shift all the data to 8 bits when pushing to FIFO
    );
    adc_set_clkdiv(ADCCKL/Fs);

    // DMA initialization
    int data_channel = dma_claim_unused_channel(true);
    int control_channel = dma_claim_unused_channel(true);

    // DMA Channel 1 - Data channel
    dma_channel_config c1 = dma_channel_get_default_config(data_channel);

    channel_config_set_transfer_data_size(&c1, DMA_SIZE_8);
    channel_config_set_read_increment(&c1, false);
    channel_config_set_write_increment(&c1, true);
    channel_config_set_dreq(&c1, DREQ_ADC);
    dma_channel_configure(data_channel, 
        &c1,              // channel config
        adc_buffer,       // dst
        &adc_hw->fifo,    // src
        ADC_BUFFER_SIZE,  // transfer count
        false             // dont start immediately
    );

    // DMA Channel 2 - Control Channel
    dma_channel_config c2 = dma_channel_get_default_config(control_channel);

    channel_config_set_transfer_data_size(&c2, DMA_SIZE_32);
    channel_config_set_read_increment(&c2, false);
    channel_config_set_write_increment(&c2, false);
    channel_config_set_chain_to(&c2, data_channel);
    dma_channel_configure(control_channel,
        &c2,
        &dma_hw->ch[data_channel].write_addr,
        &adc_buffer_start,
        1,
        false
    );


    multicore_launch_core1(core1_task);

    dma_start_channel_mask(1u << data_channel); 
    adc_run(true); 

    while (true) {
        dma_channel_wait_for_finish_blocking(data_channel); 
        memcpy(usb_buffer, adc_buffer, ADC_BUFFER_SIZE);
        dma_channel_start(control_channel); 
        
        tud_task();
        transmit_data(usb_buffer, sizeof(usb_buffer));
    }
}