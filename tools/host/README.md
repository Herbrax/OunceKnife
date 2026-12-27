# Host UI harness / preview generator

Runs the **real** `source/ui.cpp` + `source/gfx.cpp` + `source/imgui_shim.cpp`
against stub libnx (`tools/host/switch.h`) and the mock backends
(`tools/host/mock_backends.cpp`), feeds scripted button presses and captures
frames to PPM (converted to PNG with Pillow).

```sh
# from the OunceKnife root (Linux / WSL; needs g++ and Python)
mkdir -p /tmp/okbuild
g++ -std=gnu++17 -O1 -Itools/host -Iinclude -Ivendor/stb -c source/ui.cpp -o /tmp/okbuild/ui.o
g++ -std=gnu++17 -O1 -Itools/host -Iinclude -Ivendor/stb -c source/gfx.cpp -o /tmp/okbuild/gfx.o
g++ -std=gnu++17 -O1 -Itools/host -Iinclude -c source/imgui_shim.cpp -o /tmp/okbuild/shim.o
g++ -std=gnu++17 -O1 -Itools/host -Iinclude -c tools/host/mock_backends.cpp -o /tmp/okbuild/mock.o
g++ -std=gnu++17 -O1 -Itools/host -Iinclude -c tools/host/host_main.cpp -o /tmp/okbuild/main.o
gcc -O1 -Itools/host -Iinclude -c source/preload.c -o /tmp/okbuild/preload.o
gcc -O1 -Itools/host -Iinclude -c source/preload_data.c -o /tmp/okbuild/preload_data.o
gcc -O1 -Itools/host -Iinclude -c source/fonts_data.c -o /tmp/okbuild/fonts_data.o
gcc -O1 -Itools/host -Iinclude -c source/logos_data.c -o /tmp/okbuild/logos_data.o
g++ /tmp/okbuild/*.o -o tools/host/ok_preview
./tools/host/ok_preview tools/preview    # writes 28 PPM frames
# then convert PPM -> PNG (Pillow) and delete the PPMs
```

`host_main.cpp` holds the scripted tour (home → exFAT wizard → save wizard →
blacklist wizard → menu/help/about). The PNGs in `tools/preview/` were produced
this way; they are mock-state renders of the exact UI code.
