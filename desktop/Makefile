# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# Desktop build: make -C desktop, then ./desktop/ponycamp from the root.

CC      ?= cc
CFLAGS  ?= -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function
CFLAGS  += -DRENDER_PROBE -std=gnu11 -I../src -I../third_party/small3dlib $(shell sdl2-config --cflags) $(EXTRA_CFLAGS)
LDLIBS  += $(shell sdl2-config --libs) -lm -lpthread

SRCS := main.c ../src/r3d.c ../src/song.c ../src/scene.c ../src/bench.c ../src/proc.c ../src/show.c ../src/text.c ../src/overlay.c ../src/music.c

all: ponycamp story

ponycamp: $(SRCS) $(wildcard ../src/*.h)
	$(CC) $(CFLAGS) -c -O3 -ffast-math -fno-finite-math-only -o r3d.o ../src/r3d.c
	$(CC) $(CFLAGS) -o $@ $(filter-out ../src/r3d.c,$(SRCS)) r3d.o $(LDLIBS)

# the story (src/camp.c)
STORY := story.c ../src/meter.c ../src/stage.c ../src/scene.c ../src/proc.c ../src/text.c ../src/overlay.c ../src/music.c ../src/sfx.c ../src/camp.c ../src/crew.c ../src/moves.c
story: $(STORY) $(wildcard ../src/*.h)
	$(CC) $(CFLAGS) -c -O3 -ffast-math -fno-finite-math-only -o stage.o ../src/stage.c
	$(CC) $(CFLAGS) -o $@ $(filter-out ../src/stage.c,$(STORY)) stage.o $(LDLIBS)

clean:
	rm -f ponycamp story *.o

.PHONY: all clean
