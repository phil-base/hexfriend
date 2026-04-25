CC     = cc
CFLAGS = -Wall -Wextra -std=c11
LIBS   = -lncurses

hexfriend: hexfriend.c
	$(CC) $(CFLAGS) -o hexfriend hexfriend.c $(LIBS)

clean:
	rm -f hexfriend

.PHONY: clean
