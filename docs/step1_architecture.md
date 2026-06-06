# ESP32-S3 AI Round Display - Step 1

## Directory Structure

```text
esp32s3_ai_round_display/
├── CMakeLists.txt
├── sdkconfig.defaults
├── partitions.csv
├── README.md
├── managed_components/
├── components/
│   ├── bsp_board/
│   │   ├── CMakeLists.txt
│   │   ├── include/
│   │   │   ├── bsp_board.h
│   │   │   ├── bsp_display.h
│   │   │   ├── bsp_touch.h
│   │   │   ├── bsp_audio.h
│   │   │   └── bsp_button.h
│   │   └── src/
│   │       ├── bsp_board.c
│   │       ├── bsp_display.c
│   │       ├── bsp_touch.c
│   │       ├── bsp_audio.c
│   │       └── bsp_button.c
│   ├── app_ui/
│   │   ├── CMakeLists.txt
│   │   ├── include/
│   │   │   ├── app_ui.h
│   │   │   ├── ui_pages.h
│   │   │   └── ui_status.h
│   │   └── src/
│   │       ├── app_ui.c
│   │       ├── ui_pages.c
│   │       └── ui_status.c
│   ├── app_ctrl/
│   │   ├── CMakeLists.txt
│   │   ├── include/
│   │   │   ├── app_ctrl.h
│   │   │   ├── app_state.h
│   │   │   └── app_events.h
│   │   └── src/
│   │       ├── app_ctrl.c
│   │       ├── app_state.c
│   │       └── app_events.c
│   ├── audio_service/
│   │   ├── CMakeLists.txt
│   │   ├── include/
│   │   │   ├── audio_capture.h
│   │   │   ├── audio_playback.h
│   │   │   ├── audio_ringbuf.h
│   │   │   └── audio_codec_if.h
│   │   └── src/
│   │       ├── audio_capture.c
│   │       ├── audio_playback.c
│   │       ├── audio_ringbuf.c
│   │       └── audio_codec_if.c
│   ├── net_service/
│   │   ├── CMakeLists.txt
│   │   ├── include/
│   │   │   ├── wifi_mgr.h
│   │   │   ├── stt_client.h
│   │   │   ├── llm_client.h
│   │   │   ├── notion_sync.h
│   │   │   ├── podcast_client.h
│   │   │   └── horoscope_client.h
│   │   └── src/
│   │       ├── wifi_mgr.c
│   │       ├── stt_client.c
│   │       ├── llm_client.c
│   │       ├── notion_sync.c
│   │       ├── podcast_client.c
│   │       └── horoscope_client.c
│   ├── storage_service/
│   │   ├── CMakeLists.txt
│   │   ├── include/
│   │   │   ├── fs_mgr.h
│   │   │   ├── kv_store.h
│   │   │   └── image_repo.h
│   │   └── src/
│   │       ├── fs_mgr.c
│   │       ├── kv_store.c
│   │       └── image_repo.c
│   └── common/
│       ├── CMakeLists.txt
│       ├── include/
│       │   ├── app_config.h
│       │   ├── app_defs.h
│       │   ├── log_tags.h
│       │   └── err_util.h
│       └── src/
│           └── err_util.c
├── main/
│   ├── CMakeLists.txt
│   └── main.c
├── assets/
│   ├── fonts/
│   ├── images/
│   └── certs/
│       ├── openai_root_ca.pem
│       ├── notion_root_ca.pem
│       └── vendor_root_ca.pem
├── data/
│   ├── badge/
│   └── ui/
├── test/
│   ├── CMakeLists.txt
│   └── test_app_main.c
└── docs/
    ├── architecture.md
    ├── task_design.md
    └── memory_budget.md
```

## main.c Skeleton Scope

- FreeRTOS tasks:
  - `Task_UI`
  - `Task_Audio_In`
  - `Task_Network`
  - `Task_Audio_Out`
  - `Task_Main_Ctrl`
- I2S microphone and speaker initialization skeleton
- GPIO button ISR and event queue framework
- RingBuffer-based audio uplink path for streaming STT
- Basic app mode switching for record and podcast playback

The current implementation is stored in [main/main.c](/C:/Users/11581/Documents/ESP32-S3/main/main.c).

## PSRAM Allocation Recommendations

1. Keep `I2S DMA buffer`, LCD flush DMA buffer, and ISR-hot memory in internal SRAM with `MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL`.
2. Put large buffers in PSRAM: recording ring buffer, podcast download buffer, JSON scratch buffer, image decode buffer, and STT/LLM response buffers.
3. Use LVGL partial draw buffers instead of full-screen double buffering. One 360x360x16bpp frame is about 253 KB.
4. Size the uplink PCM ring buffer around `32 KB` to `96 KB`, and keep playback decode buffers separate at `32 KB` to `64 KB`.
5. Enable `CONFIG_SPIRAM` and evaluate `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC` so TLS handshake allocations prefer PSRAM.
6. Limit concurrent TLS sessions. Reuse or serialize STT, LLM, and Notion requests when possible.

## HTTPS Certificate Management Recommendations

1. Prefer `esp_crt_bundle_attach` if multiple cloud services are used.
2. If only a few fixed endpoints are used, embed only required PEM root certificates to reduce firmware size.
3. Complete SNTP time synchronization before opening HTTPS connections, otherwise certificate validity checks may fail.
4. Wrap each cloud client with an explicit certificate strategy: per-service `cert_pem` or a shared CRT bundle.
5. Do not disable certificate validation in production firmware.
