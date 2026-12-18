# LegendsVR: a VR mod for the Legends recomps (a runtime plugin: include/plugin.h, the recomp's interface).
# make            -> build/libvrmod.so
# Use: LARECOMP_PLUGINS=<this folder>/build/libvrmod.so ./play.sh   (or copy it to <game>/plugins/); README.md
CC      ?= clang
CFLAGS  ?= -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
CFLAGS  += -fPIC -std=gnu11 -Iinclude -DXR_USE_GRAPHICS_API_VULKAN -DXR_NO_PROTOTYPES
LDLIBS  := -lvulkan -lpthread -lm -ldl  # (the OpenXR loader: opened at run time, src/xrload.c)

build/libvrmod.so: src/vrmod.c src/camera.c src/body.c src/input.c src/throw.c src/config.c src/draw.c src/model.c src/romfs.c src/realball.c src/menu.c src/collide.c src/world.c src/climb.c src/outfit.c src/mega.c src/xrload.c src/ball_spv.h src/font_data.h src/vrmod.h src/vrinput.h include/plugin.h
	@mkdir -p build
	$(CC) $(CFLAGS) -shared -o $@ src/vrmod.c src/camera.c src/body.c src/input.c src/throw.c src/config.c src/draw.c src/model.c src/romfs.c src/realball.c src/menu.c src/collide.c src/world.c src/climb.c src/outfit.c src/mega.c src/xrload.c $(LDLIBS)

# the shaders - the balls, their models, the height menu (SPIR-V, committed as src/ball_spv.h: a build needs no glslc)
shaders: shaders/scene.glsl shaders/ball.vert shaders/ball.frag shaders/mesh.vert shaders/mesh.frag shaders/flat.vert shaders/flat.frag
	python3 shaders/gen.py

# the height menu's text (DejaVu Sans, committed as src/font_data.h: a build needs neither the font nor PIL)
font: tools/gen_font.py
	python3 tools/gen_font.py

# Windows: build/win/legendsvr.dll, cross-built with zig (https://ziglang.org: zig cc targets x86_64-windows-gnu, the same
# C runtime - UCRT - as the recomp's Windows build). Headers: Vulkan's and OpenXR's (the system's are fine: -idirafter puts
# them after zig's own Windows headers). No libraries needed: vulkan-1's import library is made from tools/vulkan-1.def,
# and the OpenXR loader is opened at run time (ship openxr_loader.dll - Khronos' official build - next to the plugin).
ZIG      ?= zig
WININC   ?= -idirafter /usr/include
WINSRCS  := $(filter %.c,$(filter-out build/libvrmod.so:,$(shell sed -n 's/^build\/libvrmod.so: //p' Makefile)))
windows: build/win/legendsvr.dll
build/win/libvulkan-1.a: tools/vulkan-1.def
	@mkdir -p build/win
	$(ZIG) dlltool -d $< -l $@ -m i386:x86-64
build/win/legendsvr.dll: $(WINSRCS) src/ball_spv.h src/font_data.h src/vrmod.h src/vrinput.h src/plat.h src/xrload.h include/plugin.h build/win/libvulkan-1.a
	$(ZIG) cc -target x86_64-windows-gnu -O2 -g0 -std=gnu11 -Wall -Wno-unused-parameter -Wno-missing-field-initializers \
	  -Iinclude $(WININC) -DXR_USE_GRAPHICS_API_VULKAN -DXR_NO_PROTOTYPES -D_FILE_OFFSET_BITS=64 -DWIN32_LEAN_AND_MEAN -DNOMINMAX \
	  -shared -o $@ $(WINSRCS) build/win/libvulkan-1.a
	rm -f build/win/*.pdb build/win/*.lib

# Linux arm64 (the Steam Frame, SteamOS on ARM): build-arm64/libvrmod.so, cross-built with zig against glibc 2.34; Vulkan is
# linked through a stub made here from the same function list (the device's own libvulkan.so.1 is used at run time).
arm64: build-arm64/libvrmod.so
build-arm64/stub/libvulkan.so: tools/vulkan-1.def
	@mkdir -p build-arm64/stub
	tail -n +3 $< | sed 's/.*/void &(void) {}/' > build-arm64/stub/vk.c
	$(ZIG) cc -target aarch64-linux-gnu.2.34 -shared -o $@ build-arm64/stub/vk.c -Wl,-soname,libvulkan.so.1
build-arm64/libvrmod.so: $(WINSRCS) src/ball_spv.h src/font_data.h src/vrmod.h src/vrinput.h src/plat.h src/xrload.h include/plugin.h build-arm64/stub/libvulkan.so
	$(ZIG) cc -target aarch64-linux-gnu.2.34 -mcpu=generic+v8_2a -O2 -g0 -std=gnu11 -fPIC -Iinclude $(WININC) \
	  -DXR_USE_GRAPHICS_API_VULKAN -DXR_NO_PROTOTYPES -shared -o $@ $(WINSRCS) -Lbuild-arm64/stub -lvulkan -lpthread -lm -ldl

clean:
	rm -rf build build-arm64
.PHONY: clean shaders font windows arm64
