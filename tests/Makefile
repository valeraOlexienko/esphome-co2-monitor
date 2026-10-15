# Host unit tests for the pure firmware logic (co2-sensor/co2_logic.h and
# co2-sensor/rtc_graph.h). Needs only a C++17 compiler.
#
#   make -C tests build   # compile only
#   make -C tests test    # compile and run
#   make -C tests clean

CXX      ?= c++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -O1
BIN      := build/test_logic
SRC      := test_logic.cpp
HDRS     := ../co2-sensor/co2_logic.h ../co2-sensor/rtc_graph.h

.PHONY: build test clean

build: $(BIN)

$(BIN): $(SRC) $(HDRS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $(SRC)

test: $(BIN)
	./$(BIN)

clean:
	rm -rf build
