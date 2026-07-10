# Embedded WebAssembly Sources

`vrc7_synth(5).html` embeds the compiled modules as base64 so it remains a single-file application. These are the corresponding editable sources.

`opll.c` and `opll.h` are Copyright (C) 2019-2023 Nuke.YKT and GPL-2.0-or-later. When distributing the HTML containing the compiled OPLL module, distribute these sources and preserve that license.

Build the OPLL module:

```bash
clang --target=wasm32-unknown-unknown -O3 -nostdlib \
  -Wl,--no-entry -Wl,--export-memory \
  -Wl,--export=opll_reset -Wl,--export=opll_write \
  -Wl,--export=opll_clock_frame -Wl,--export=opll_frame_ptr \
  -Wl,--export=opll_cycles \
  opll.c opll_wasm_wrapper.c -o opll_core.wasm
```

Build the 2A03 core:

```bash
clang --target=wasm32-unknown-unknown -O3 -msimd128 -nostdlib \
  -Wl,--no-entry -Wl,--export-memory \
  -Wl,--export=apu_reset -Wl,--export=apu_write \
  -Wl,--export=apu_clock -Wl,--export=apu_output \
  -Wl,--export=apu_dmc_memory_ptr -Wl,--export=apu_scope_ptr \
  apu_core.c -o apu_core.wasm
```

After rebuilding, base64-encode the `.wasm` files and replace the matching constants in the HTML.
