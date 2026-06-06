# Memory Budget Draft

## Internal SRAM

- I2S DMA descriptors and DMA buffers
- LVGL flush buffer
- ISR-hot queues and event objects

## PSRAM

- PCM ring buffer
- Podcast download buffer
- JSON parsing buffers
- Image decode buffers
- TLS large allocations when enabled
