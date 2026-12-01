# Host build (Linux, any C11 compiler): `make test` runs the portable tests,
# `make` builds a blockmap that analyses saved snapshots with -f.
# QNX build: `make qnx` after sourcing the SDP 8.0 environment (qnxsdp-env.sh).
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror -D_POSIX_C_SOURCE=200809L
CORE = src/snapshot.c src/graph.c src/render.c src/watch.c
QNX_ARCH ?= x86_64

all: build/blockmap

build/blockmap: $(CORE) src/main.c src/model.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(CORE) src/main.c

build/test_blockmap: $(CORE) tests/test_blockmap.c src/model.h
	@mkdir -p build
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ $(CORE) tests/test_blockmap.c

test: build/test_blockmap build/blockmap
	./build/test_blockmap
	./tests/cli.sh
	python3 tests/test_view.py

qnx:
	@mkdir -p build/qnx-$(QNX_ARCH)
	qcc -Vgcc_nto$(QNX_ARCH) -std=gnu11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -o build/qnx-$(QNX_ARCH)/blockmap $(CORE) src/source_qnx.c src/main.c

clean:
	rm -rf build

.PHONY: all test qnx clean

DEMOS = demo_deadlock demo_mutex demo_inversion demo_bottleneck demo_stress probe_owner
qnx-demos:
	@mkdir -p build/qnx-$(QNX_ARCH)
	for d in $(DEMOS); do qcc -Vgcc_nto$(QNX_ARCH) -std=gnu11 -D_QNX_SOURCE -O1 -Wall -Wextra -o build/qnx-$(QNX_ARCH)/$$d demos/$$d.c || exit 1; done

.PHONY: qnx-demos
