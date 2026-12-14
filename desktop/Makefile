# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# Desktop build: make -C desktop, then ./desktop/ponycamp from the root.

CC      ?= cc
CFLAGS  ?= -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function
CFLAGS  += -DRENDER_PROBE -std=gnu11 -I../src -I../third_party/small3dlib $(shell sdl2-config --cflags) $(EXTRA_CFLAGS)
LDLIBS  += $(shell sdl2-config --libs) -lm -lpthread

SRCS := main.c ../src/render.c ../src/render_core.c ../src/render_core_b.c ../src/scene.c ../src/bench.c ../src/proc.c ../src/show.c ../src/text.c ../src/overlay.c ../src/music.c

ponycamp: $(SRCS) $(wildcard ../src/*.h)
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDLIBS)

clean:
	rm -f ponycamp

.PHONY: clean
