# Task Design

## Priorities

- `Task_Main_Ctrl`: high
- `Task_Audio_In`: high
- `Task_Audio_Out`: high
- `Task_Network`: medium
- `Task_UI`: medium

## Core Rules

- Do not block `Task_UI` with network or storage calls.
- Keep DMA-facing audio buffers in internal SRAM.
- Serialize mode transitions in the main control task.
