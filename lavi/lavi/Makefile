CXX := clang++
CXXFLAGS := -std=c++20 -Wall -Wextra -Wpedantic -pthread -O2
SRC := src/main.cpp src/json.cpp src/task_scheduler.cpp
TARGET := bin/task_scheduler

.PHONY: all clean run test

all: $(TARGET)

$(TARGET): $(SRC)
	mkdir -p bin
	$(CXX) $(CXXFLAGS) $(SRC) -o $(TARGET)

run: $(TARGET)
	./$(TARGET) --input examples/tasks.json --workers 4 --dot task_graph.dot

test: $(TARGET)
	sh tests/smoke_test.sh

clean:
	rm -rf bin task_graph.dot
