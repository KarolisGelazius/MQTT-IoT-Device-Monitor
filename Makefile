CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Werror -O2
LDFLAGS = -lmosquitto -lcjson

TARGET = iot_monitor
SRC = main.c

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(SRC) -o $(TARGET) $(LDFLAGS)

clean:
	rm -f $(TARGET) *.log
