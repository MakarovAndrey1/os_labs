CC = gcc
CFLAGS = -Wall -Wextra -O2 -std=gnu11
LDLIBS = -pthread

all: d

det: d.c
	$(CC) $(CFLAGS) -o d d.c $(LDLIBS)
	
clean:
	rm -f d
