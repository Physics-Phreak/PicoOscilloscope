# Oscilloscope

An minimal embedded oscilloscope project meant to run on my RaspberryPi Pico. I wrote this out of requirement because I didnt have anything at hand to read and plot signals at high speeds. The FFT was just a feature I thought of adding later. Feel free to use this project as you please.

This may not be the most optimised way of accomplishing this, but it's good enough for whatever I will be using it for at this point.

## Features
- Real-time signal capture and display
- Real-time FFT
- Easily modifiable source code to allow custom sampling rates and FFT sizes

## Credits
- V. Hunter Adam's course on the RPi Pico, and related code examples on his website. This is where I learnt almost all that I know about setting up real-time data processing pipelines and peforming FFT on the MCU.
- The GUI for both the oscilloscope and FFT are entirely vibe-coded. The intent of the project was to learn the entire pipeline on the MCU side, so I offloaded the entire frontend to LLMs.