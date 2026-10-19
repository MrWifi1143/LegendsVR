# LegendsVR: a VR mod for the Legends recomps (a runtime plugin, runtime/plugin.h in the recomp's source).
# make            -> build/libvrmod.so
# Use: LARECOMP_PLUGINS=<this folder>/build/libvrmod.so ./play.sh   (or copy it to <game>/plugins/); README.md
RECOMP ?= ../PLARecomp
CC      ?= clang
CFLAGS  ?= -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
CFLAGS  += -fPIC -std=gnu11 -I$(RECOMP)/runtime -DXR_USE_GRAPHICS_API_VULKAN
LDLIBS  := -lopenxr_loader -lvulkan -lpthread -lm

build/libvrmod.so: src/vrmod.c src/camera.c src/vrmod.h $(RECOMP)/runtime/plugin.h
	@mkdir -p build
	$(CC) $(CFLAGS) -shared -o $@ src/vrmod.c src/camera.c $(LDLIBS)

clean:
	rm -rf build
.PHONY: clean
