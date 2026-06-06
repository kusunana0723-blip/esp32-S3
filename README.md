# esp32s3_ai_round_display

ESP32-S3 desktop smart round-screen terminal based on ESP-IDF v5.x.

## Current Scope

- FreeRTOS task skeleton for UI, audio input, network uplink, audio output, and main control
- I2S microphone and speaker initialization skeleton
- GPIO button interrupt framework
- Initial component layout for UI, control, audio, network, storage, and BSP layers

## Next Steps

- Replace placeholder GPIO/I2S mappings with Waveshare board values
- Add Wi-Fi provisioning and reconnect state machine
- Implement streaming STT client and LLM summary workflow
- Integrate LVGL display and touch drivers
