# LegendsVR: a VR mod for the Legends recomps (a runtime plugin: include/plugin.h, the recomp's interface).
# make            -> build/libvrmod.so
# Use: LARECOMP_PLUGINS=<this folder>/build/libvrmod.so ./play.sh   (or copy it to <game>/plugins/); README.md
CC      ?= clang
CFLAGS  ?= -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
CFLAGS  += -fPIC -std=gnu11 -Iinclude -DXR_USE_GRAPHICS_API_VULKAN
LDLIBS  := -lopenxr_loader -lvulkan -lpthread -lm

build/libvrmod.so: src/vrmod.c src/camera.c src/body.c src/input.c src/throw.c src/config.c src/draw.c src/model.c src/romfs.c src/realball.c src/menu.c src/collide.c src/world.c src/climb.c src/outfit.c src/mega.c src/ball_spv.h src/font_data.h src/vrmod.h src/vrinput.h include/plugin.h
	@mkdir -p build
	$(CC) $(CFLAGS) -shared -o $@ src/vrmod.c src/camera.c src/body.c src/input.c src/throw.c src/config.c src/draw.c src/model.c src/romfs.c src/realball.c src/menu.c src/collide.c src/world.c src/climb.c src/outfit.c src/mega.c $(LDLIBS)

# the shaders - the balls, their models, the height menu (SPIR-V, committed as src/ball_spv.h: a build needs no glslc)
shaders: shaders/scene.glsl shaders/ball.vert shaders/ball.frag shaders/mesh.vert shaders/mesh.frag shaders/flat.vert shaders/flat.frag
	python3 shaders/gen.py

# the height menu's text (DejaVu Sans, committed as src/font_data.h: a build needs neither the font nor PIL)
font: tools/gen_font.py
	python3 tools/gen_font.py

clean:
	rm -rf build
.PHONY: clean shaders font
