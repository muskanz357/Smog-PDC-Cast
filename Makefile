CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++14 -ffp-contract=off -Wall -Wextra

serial: serial.cpp
	$(CXX) $(CXXFLAGS) serial.cpp -o serial

test: serial
	./serial --selftest

clean:
	rm -f serial
