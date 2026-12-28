CXX      ?= g++
CXXFLAGS ?= -O3 -march=native -std=c++17 -Wall -Wextra -pthread
SRC      := $(filter-out src/solver_stub.cpp,$(wildcard src/*.cpp))
OBJ      := $(SRC:src/%.cpp=build/%.o)

sgs: $(OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJ)

build/%.o: src/%.cpp $(wildcard src/*.h)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -c $< -o $@

test: sgs
	./sgs selftest

# Rebuilds the trained hit/stand strategy, the example solves and their checks (about 15 minutes on 2 cores).
solves: sgs
	./sgs bj-train --players 2-6 --iters 30000000 --out data/bj_policy.bin
	./sgs bj-chart --json out/bj_charts.json
	./sgs bj-check --players 2-6 --iters 3000000 > out/bj_check.log
	./sgs solve --flop Th9h2c --players 3 --iters 20000000 --out out/plo4_3way.bin --json out/plo4_3way.json
	./sgs solve --flop Th9h2c --players 4 --iters 60000000 --out out/plo4_4way.bin --json out/plo4_4way.json
	./sgs solve --game plojack --flop Th9h2c --players 3 --iters 20000000 --out out/plojack_3way.bin --json out/plojack_3way.json
	for s in plo4_3way plo4_4way plojack_3way; do ./sgs check --solve out/$$s.bin --iters 40000000 --sim 6000000 > out/$$s.check.log; done
	python3 tools/build_web.py

clean:
	rm -rf build sgs

.PHONY: test solves clean
