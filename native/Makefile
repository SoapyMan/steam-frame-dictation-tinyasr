ROOT := $(abspath ..)
WHISPER_DIR := $(ROOT)/lib/whisper
INCLUDE_DIR := $(ROOT)/include
PREFIX ?= $(ROOT)
GIT_REVISION := $(shell git -C $(ROOT) describe --always --dirty --broken 2>/dev/null || echo unknown)
CFLAGS := -O3 -flto -DNDEBUG -Wall -Wextra -I$(INCLUDE_DIR) -DGIT_REVISION=\"$(GIT_REVISION)\"

# Speech backend: tinyasr (default) or whisper. The former needs TINYASR_DIR, a tinyasr checkout, and
# TINYASR_LIB, its libtinyasr.a (cargo build --release --features c-api).
BACKEND ?= tinyasr
ifeq ($(BACKEND),tinyasr)
TINYASR_DIR ?= $(ROOT)/../tinyasr
TINYASR_LIB ?= $(TINYASR_DIR)/target/release/libtinyasr.a
CFLAGS += -I$(TINYASR_DIR)/include
LDFLAGS :=
LDLIBS := $(TINYASR_LIB) -lm -lpthread -ldl
else
LDFLAGS := -L$(WHISPER_DIR) -Wl,-rpath,'$$ORIGIN/../lib/whisper'
LDLIBS := -lwhisper -lggml -lggml-base -lggml-cpu -lm -lpthread
endif

SOURCES := main.c util.c queues.c feedback.c output_uinput.c output_unicode.c audio_pw.c audio_policy.c transcriber.c dictionary.c transcriber_$(BACKEND).c session.c
OBJECTS := $(SOURCES:.c=.o) gamescope-input-method.o
PROTOCOL := $(ROOT)/third_party/gamescope/gamescope-input-method.xml
LDLIBS += -lwayland-client -lxcb
TARGET := steam-frame-dictation

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS) $(LDLIBS)

gamescope-input-method-client.h: $(PROTOCOL)
	wayland-scanner client-header $< $@

gamescope-input-method.c: $(PROTOCOL)
	wayland-scanner private-code $< $@

output_unicode.o gamescope-input-method.o: gamescope-input-method-client.h

%.o: %.c app.h
	$(CC) $(CFLAGS) -c $< -o $@

install: $(TARGET)
	install -Dm755 $(TARGET) $(PREFIX)/bin/$(TARGET)

clean:
	rm -f $(TARGET) *.o gamescope-input-method.c gamescope-input-method-client.h
