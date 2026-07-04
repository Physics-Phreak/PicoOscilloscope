/*
List of requirements: (to turn this into a companion library for the extention board)
2. Wave generator must be made more flexible, with pwm config and pre-definied parameterized wavforms,
    also understand how to properly tune the RC filter to get best output
3. FFT and other transforms must be implemented
4. See if improvements can be made to the data transmission
5. Sort out efficient multicore processing
6. Improve the GUI (vibe-code it fully)
7. audio processing functions for the extention boards (separate project)
8. find a way to package it as a proper library, with API and documentation, and push to github
*/

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/adc.h"
#include "hardware/dma.h"
#include "hardware/pwm.h"
#include "tusb.h"

#define ADC_PIN 26
#define PWM_PIN 15

#define ADC_BUFFER_SIZE 2048 // Total
#define FFT_BUFFER_SIZE 1024 // Will have to be half of above
#define FFT_BUFFER_SIZE_P2 10

#define ADCCKL 48000000.0 // ADC clock frequency (48 MHz)
#define Fs 10000.0 // 44.1kHz sampling rate, ~22.6uS between samples

uint8_t adc_buffer[ADC_BUFFER_SIZE]; // ADC Always gives 16 bit data, with only the least significant 8 bits being used
uint8_t* adc_buffer_start = adc_buffer;
uint8_t* adc_buffer_middle = adc_buffer + (ADC_BUFFER_SIZE/2);
uint8_t* usb_buffer;;

// Setting up fixed point math [Used V Hunter Adam's guide to fixed point math as reference]
typedef int32_t fix; // Used as 16.15

#define fix_mult(a, b) ((fix)(((int64_t)(a))*((int64_t)(b)) >> 15))
#define fix_div(a, b) ((fix)((((int64_t)(a)) << 15) / (b)))

#define uint8_2_fix(a) ((fix)((fix)(a) << 15))
#define fix_2_uint8(a) ((uint8_t)((a) >> 15))

#define float_to_fix(a) ((fix)((a) * 32768.0))
#define fix_to_float(a) ((float)(a) / 32768.0)

#define min(a,b) ((a) < (b) ? (a) : (b))
#define max(a,b) ((a) > (b) ? (a) : (b))

// FFT Spectrum Buffers
fix fft_spect_real[FFT_BUFFER_SIZE];
fix fft_spect_img[FFT_BUFFER_SIZE];

#define BIT_REVERSAL_SHIFT (16 - FFT_BUFFER_SIZE_P2)

// Sine table

fix sinTable[FFT_BUFFER_SIZE];
fix window[FFT_BUFFER_SIZE];
#define zero_point_4 float_to_fix(0.4f)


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
    // Reference: https://www.pschatzmann.ch/home/2021/02/19/tinyusb-a-simple-tutorial/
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

void fft(uint8_t* input) {
    // Implementation of radix-2 FFT for a 8bit input signal.
    // N is the number of samples as a power of 2 [i.e. 2^N samples exist].    
    // fixed point arithmetic is used.

    // Modified version of the radix-2 FFT I wrote for my DSP Library project.

    // Also for my own future reference, I have included the following relations
    //      dw = w_s/N where dw is the angular frequency resolution,
    //              w_s is the sampling frequency (in rad/s),
    //              N is the number of samples in the signal (not the same N as the input parameter)
    //
    //      frequency (in Hz) corresponding to the kth FFT bin = k*f_s/N
    //              where f_s is the sampling frequency in Hz, 
    //              N is the number of samples in the signal (not the same N as the input parameter)
    //      Hence in cases where f_s = N (in value), f = k (again in value)

    uint16_t twiddleIndex;
    fix twiddleReal = float_to_fix(0.0f);
    fix twiddleImg = float_to_fix(0.0f);

    fix evenReal = float_to_fix(0.0f);
    fix evenImg = float_to_fix(0.0f);
    fix oddReal = float_to_fix(0.0f);
    fix oddImg = float_to_fix(0.0f);

    uint32_t sum = 0;
    for (uint16_t i = 0; i < FFT_BUFFER_SIZE; i++) {
        sum += input[i];
    }

    fix dc = uint8_2_fix((uint8_t)(sum >> FFT_BUFFER_SIZE_P2)); // DC offset of the input signal


    // Fourier transform loop variables
    uint16_t batch_size = 1;
    uint16_t num_batches = FFT_BUFFER_SIZE;

    // For bit reversal
    uint16_t m;   // one of the indices being swapped
    uint16_t mr ; // the other index being swapped (r for reversed)
    // Code below based on that found here: 
    // https://graphics.stanford.edu/~seander/bithacks.html#BitReverseObvious
    for (m=0; m<(FFT_BUFFER_SIZE); m++) {
        // swap odd and even bits
        mr = ((m >> 1) & 0x5555) | ((m & 0x5555) << 1);
        // swap consecutive pairs
        mr = ((mr >> 2) & 0x3333) | ((mr & 0x3333) << 2);
        // swap nibbles ... 
        mr = ((mr >> 4) & 0x0F0F) | ((mr & 0x0F0F) << 4);
        // swap bytes
        mr = ((mr >> 8) & 0x00FF) | ((mr & 0x00FF) << 8);
        // shift down mr
        mr >>= BIT_REVERSAL_SHIFT;
        
        fft_spect_real[mr] = fix_mult((uint8_2_fix(input[m]) - dc), window[m]);
        fft_spect_img[mr] = float_to_fix(0.0f);
    }

    // FFT operations start from here
    for (uint16_t k = 1; k <=FFT_BUFFER_SIZE_P2; k++) { 
        // k is the pass number, from 1 to N
        batch_size <<= 1; // batch size is 2^k [number of values in odd and even transform together]
        num_batches >>= 1; // number of batches is 2^(N-k)

        // Between all the batches, we iterate through values with the same twiddle factor
        // There are batch_size/2 of these values (number of terms in the even transform)
        // This loop iterates through all twiddle values for the current pass
        for (uint16_t i = 0; i < batch_size/2; i++) {
            // The twiddle factors are ith power of (W_N to the power of num_samples/batch_size) 
            twiddleIndex = i * num_batches;
            twiddleReal = sinTable[twiddleIndex + FFT_BUFFER_SIZE/4] >> 1;
            twiddleImg = -sinTable[twiddleIndex] >> 1;
            
            // Now we iterate through all the batches, 
            //  and operate on the terms with the above twiddle value
            for (uint16_t j = 0; j < FFT_BUFFER_SIZE; j += batch_size) {
                // The loop jumps to the start of each batch
                //    and the even and odd terms corresponding
                //    to the current twiddle factor are operated on
                evenReal = fft_spect_real[j + i] >> 1;
                evenImg = fft_spect_img[j + i] >> 1;
                oddReal = fix_mult(fft_spect_real[j + i + batch_size/2], twiddleReal) 
                            - fix_mult(fft_spect_img[j + i + batch_size/2], twiddleImg);
                oddImg = fix_mult(fft_spect_real[j + i + batch_size/2], twiddleImg) 
                            + fix_mult(fft_spect_img[j + i + batch_size/2], twiddleReal);

                fft_spect_real[j + i] = evenReal + oddReal;
                fft_spect_img[j + i] = evenImg + oddImg;
                fft_spect_real[j + i + batch_size/2] = evenReal - oddReal;
                fft_spect_img[j + i + batch_size/2] = evenImg - oddImg;
            }
        }
    }

    // saving the magnitude in the array for the real part
    for (uint16_t i = 0; i < FFT_BUFFER_SIZE; i++) {
        fft_spect_real[i] = abs(fft_spect_real[i]);
        fft_spect_img[i] = abs(fft_spect_img[i]);

        // fft_spect_real[i] = max(fft_spect_real[i], fft_spect_img[i]) 
        //                     + fix_mult(zero_point_4, min(fft_spect_real[i], fft_spect_img[i]));

        fft_spect_real[i]  = fix_mult(fft_spect_real[i], fft_spect_real[i]) 
                            + fix_mult(fft_spect_img[i], fft_spect_img[i]);
    }
}


void run_fft () {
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
    adc_set_clkdiv(ADCCKL/Fs - 1.0);

    // DMA initialization
    int data_channel = dma_claim_unused_channel(true);
    int control_channel_1 = dma_claim_unused_channel(true);
    int control_channel_2 = dma_claim_unused_channel(true);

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
        ADC_BUFFER_SIZE/2,  // transfer count
        false             // dont start immediately
    );

    // DMA Channel 2 - Control Channel
    dma_channel_config c2 = dma_channel_get_default_config(control_channel_1);

    channel_config_set_transfer_data_size(&c2, DMA_SIZE_32);
    channel_config_set_read_increment(&c2, false);
    channel_config_set_write_increment(&c2, false);
    channel_config_set_chain_to(&c2, data_channel); // Will reconfigure and restart this channel
    dma_channel_configure(control_channel_1,
        &c2,
        &dma_hw->ch[data_channel].write_addr,
        &adc_buffer_middle,
        1,
        false
    );

    // DMA Channel 3 - Control Channel
    dma_channel_config c3 = dma_channel_get_default_config(control_channel_2);

    channel_config_set_transfer_data_size(&c3, DMA_SIZE_32);
    channel_config_set_read_increment(&c3, false);
    channel_config_set_write_increment(&c3, false);
    channel_config_set_chain_to(&c3, data_channel); // Will set to second buffer and restart this channel
    dma_channel_configure(control_channel_2,
        &c3,
        &dma_hw->ch[data_channel].write_addr,
        &adc_buffer_start,
        1,
        false
    );

    
    // Precomputing Sine Table
    // Each index of the sinTable corresponds to sin(2*pi*i/num_samples) => W_N^i
    for (unsigned int i = 0; i < FFT_BUFFER_SIZE / 4; i++) sinTable[i] = float_to_fix(sinf(2.0f * M_PI * i / FFT_BUFFER_SIZE));
    for (unsigned int i = 0; i < FFT_BUFFER_SIZE / 4; i++) {
        sinTable[i + FFT_BUFFER_SIZE/4] = sinTable[FFT_BUFFER_SIZE/4 - (i + 1)];
        sinTable[i + FFT_BUFFER_SIZE/2] = -sinTable[i];
        sinTable[i + 3*FFT_BUFFER_SIZE/4] = -sinTable[i + FFT_BUFFER_SIZE/4];
    }

    // Computing the window function (Hanning window)
    for (unsigned int i = 0; i < FFT_BUFFER_SIZE; i++)
        window[i] = float_to_fix(0.5 * (1.0 - cosf(6.283 * ((float) i) / ((float)FFT_BUFFER_SIZE))));


    // multicore_launch_core1(core1_task);

    /*
        How this should work is we have a two 2048 sample buffers (or a single 4096 one). 
        The ADC fills one of them while the fft works on the other.And then they switch the buffers they are working on.
        we could have a third USB transmission buffer if this part is taking too long, but we have to find a wait to check how long fft + usb is taking.
        the idea is to eliminate memcpy as much as possible, and have the adc running continuously.
        if required the buffer sizes can be increased.
        the fft can run on the primamry core initially, but we can think of optimisations later depending on additional functionality to be added.

        each extra buffer requires its own dma control channel
    */

    // fix test_buffer[FFT_BUFFER_SIZE];
    // for (int i = 0; i < FFT_BUFFER_SIZE; i ++) test_buffer[i] = ((fix)i << 15);
    // usb_buffer = (uint8_t *)test_buffer; // USB buffer is the same as the real part of the FFT spectrum

    dma_start_channel_mask(1u << data_channel); 
    adc_run(true); 

    while (true) {
        tud_task();

        // Fill and process first half
        dma_channel_wait_for_finish_blocking(data_channel);
        dma_channel_start(control_channel_1);

        fft(adc_buffer_start);
        usb_buffer = (uint8_t *)fft_spect_real; // USB buffer is the same as the real part of the FFT spectrum
        transmit_data(usb_buffer, FFT_BUFFER_SIZE * sizeof(fix));

        // Fill and process second half
        dma_channel_wait_for_finish_blocking(data_channel);
        dma_channel_start(control_channel_2);

        fft(adc_buffer_middle);
        usb_buffer = (uint8_t *)fft_spect_real; // USB buffer is the same as the real part of the FFT spectrum
        transmit_data(usb_buffer, FFT_BUFFER_SIZE * sizeof(fix));
    }
}

void run_oscilloscope() {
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
    adc_set_clkdiv(ADCCKL/Fs - 1.0);

    // DMA initialization
    int data_channel = dma_claim_unused_channel(true);
    int control_channel_1 = dma_claim_unused_channel(true);
    int control_channel_2 = dma_claim_unused_channel(true);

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
        ADC_BUFFER_SIZE/2,  // transfer count
        false             // dont start immediately
    );

    // DMA Channel 2 - Control Channel
    dma_channel_config c2 = dma_channel_get_default_config(control_channel_1);

    channel_config_set_transfer_data_size(&c2, DMA_SIZE_32);
    channel_config_set_read_increment(&c2, false);
    channel_config_set_write_increment(&c2, false);
    channel_config_set_chain_to(&c2, data_channel); // Will reconfigure and restart this channel
    dma_channel_configure(control_channel_1,
        &c2,
        &dma_hw->ch[data_channel].write_addr,
        &adc_buffer_middle,
        1,
        false
    );

    // DMA Channel 3 - Control Channel
    dma_channel_config c3 = dma_channel_get_default_config(control_channel_2);

    channel_config_set_transfer_data_size(&c3, DMA_SIZE_32);
    channel_config_set_read_increment(&c3, false);
    channel_config_set_write_increment(&c3, false);
    channel_config_set_chain_to(&c3, data_channel); // Will set to second buffer and restart this channel
    dma_channel_configure(control_channel_2,
        &c3,
        &dma_hw->ch[data_channel].write_addr,
        &adc_buffer_start,
        1,
        false
    );

    dma_start_channel_mask(1u << data_channel); 
    adc_run(true); 

    while (true) {
        tud_task();

        // Fill and process first half
        dma_channel_wait_for_finish_blocking(data_channel);
        dma_channel_start(control_channel_1);

        usb_buffer = adc_buffer_start;
        transmit_data(usb_buffer, FFT_BUFFER_SIZE);

        // Fill and process second half
        dma_channel_wait_for_finish_blocking(data_channel);
        dma_channel_start(control_channel_2);

        usb_buffer = adc_buffer_middle;
        transmit_data(usb_buffer, FFT_BUFFER_SIZE);
    }
}

int main() {
    // run_oscilloscope();
    run_fft();
}