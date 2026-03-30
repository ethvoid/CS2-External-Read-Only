# Threaded Runtime Integration

This module provides a production-oriented threading architecture for your existing ImGui project while keeping all ImGui work on the main thread.

## Files

- `frame_types.h`
  - Raw snapshot, ESP frame, nade frame, render cache structs.
- `published_buffer.h`
  - Worker-writable back buffer + lock-safe front publish/copy.
- `threaded_runtime.h`
  - Thread controller with:
    - Entity update loop
    - ESP preprocessing loop
    - Nade preprocessing loop
    - Optional low-priority asset/config loop

## Main-thread rule

Dear ImGui must remain on the main thread:

- `ImGui::NewFrame`, `Begin/End`, all widgets and draw lists on main.
- Worker threads only produce cached data.
- Main thread reads stable copies and renders from those copies.

## Suggested integration path

1. Create worker callbacks around your existing data readers/builders.
2. Start `ThreadedRuntime` after process/module initialization.
3. Update runtime toggles from config + current tab each frame.
4. Read `RenderFrameCache` copy on main and render from it.
5. Keep old direct paths as fallback while migrating feature-by-feature.

