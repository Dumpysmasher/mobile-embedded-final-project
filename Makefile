CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic

.PHONY: all clean test

all: pip_server pip_collector

pip_server: src/server.cpp
	$(CXX) $(CXXFLAGS) -o $@ $<

pip_collector: src/collector.cpp
	$(CXX) $(CXXFLAGS) -o $@ $<

test: all
	bash tests/smoke.sh

clean:
	rm -f pip_server pip_collector
