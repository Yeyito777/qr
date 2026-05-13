CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin

TARGET = qr
OBJS = qr.o qrcodegen.o

.PHONY: all install clean uninstall

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

qr.o: qr.c qrcodegen.h
qrcodegen.o: qrcodegen.c qrcodegen.h

install: $(TARGET)
	mkdir -p $(BINDIR)
	install -m 0755 $(TARGET) $(BINDIR)/$(TARGET)

uninstall:
	rm -f $(BINDIR)/$(TARGET)

clean:
	rm -f $(TARGET) $(OBJS)
