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

# The same solver for the browser (the "Ask the solver" tab of the viewer). Needs Emscripten's em++.
# Writes web/sgs/: the WebAssembly build, plus a copy of the library, the stored solves and the hit/stand policy for it to read.
EMXX ?= em++
wasm:
	@mkdir -p web/sgs/fs/data
	$(EMXX) -O3 -std=c++17 -pthread $(SRC) -o web/sgs/sgs.js \
		-sMODULARIZE=1 -sEXPORT_NAME=createSgs -sEXIT_RUNTIME=0 -sENVIRONMENT=worker \
		-sEXPORTED_FUNCTIONS='["_sgs_run","_malloc","_free"]' -sEXPORTED_RUNTIME_METHODS='["FS","allocateUTF8"]' \
		-sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=268435456 -sMAXIMUM_MEMORY=2147483648 \
		-sPTHREAD_POOL_SIZE='navigator.hardwareConcurrency+4' -Wno-pthreads-mem-growth
	rm -rf web/sgs/fs/library && cp -r library web/sgs/fs/library
	cp data/bj_policy.bin web/sgs/fs/data/
	mkdir -p web/sgs/fs/out && cp out/*.bin web/sgs/fs/out/
	cd web/sgs/fs && find . -type f ! -name index.json | sed 's|^\./||' | sort | python3 -c 'import sys, json; print(json.dumps(sys.stdin.read().split()))' > index.json

clean:
	rm -rf build sgs web/sgs

.PHONY: test solves wasm clean
