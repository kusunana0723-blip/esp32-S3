# Architecture Notes

- `Task_Main_Ctrl` owns mode switching and conflict arbitration between recording and playback.
- `Task_Audio_In` captures microphone PCM and pushes fixed-size chunks into a ring buffer.
- `Task_Network` owns Wi-Fi, STT uplink, LLM summary flow, and cloud sync.
- `Task_Audio_Out` is reserved for podcast stream download, decode, and speaker playback.
- `Task_UI` runs LVGL timing and state visualization without blocking audio paths.
