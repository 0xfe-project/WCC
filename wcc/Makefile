CC = cc
CFLAGS = -std=c11 -Wall -Wextra -Wno-switch -Wno-missing-field-initializers -Wno-sign-compare -O2

SRCS = main.c target.c tokenize.c preprocess.c unicode.c strings.c hashmap.c type.c parse.c align.c dump.c \
       njvm_bin.c njvm_ir.c codegen.c cache.c \
       embed.c libc_files.c libc_src.c
OBJS = $(SRCS:.c=.o)

wcc: $(OBJS)
	$(CC) -o $@ $^

$(OBJS): wcc.h njvm.h cache.h embed.h

main.o: ../Cargo.toml
main.o: CPPFLAGS += -DWCC_VERSION='"$(shell sed -n 's/^version = "\(.*\)"/\1/p' ../Cargo.toml)"'

test: wcc
	cd $(CURDIR) && ./test/escape.sh
	cd $(CURDIR) && ./test/deps-test.sh
	cd $(CURDIR) && ./test/cache.sh
	cd $(CURDIR) && ./test/libc-parse.sh
	cd $(CURDIR) && ./test/e2e.sh || [ $$? -eq 77 ]
	cd $(CURDIR) && ./test/init-large.sh || [ $$? -eq 77 ]
	cd $(CURDIR) && ./test/gpu-wasm-wgsl-e2e.sh || [ $$? -eq 77 ]
	cd $(CURDIR) && ./test/test.sh || [ $$? -eq 77 ]
	cd $(CURDIR) && ./test/dump-test.sh || [ $$? -eq 77 ]
	cd $(CURDIR) && ./test/target-layout.sh
	cd $(CURDIR) && ./test/linux-headers.sh
	cd $(CURDIR) && ./test/njvm-v2-codegen.sh
	cd $(CURDIR) && ./test/driver-cache.sh

clean:
	rm -f $(OBJS) wcc wcc-aot libaot_rt.a libnjvm_gpu_rt.a

.PHONY: test clean

.PHONY: native check-native
native: wcc
	$(MAKE) -C ../aot_rt
	cargo build --release --manifest-path ../Cargo.toml -p wcc-aot -p wcc-gpu-rt --target-dir ../target
	cp ../target/release/wcc-aot wcc-aot
	cp ../aot_rt/target/libaot_rt.a .
	cp ../target/release/libnjvm_gpu_rt.a .

check-native: native
	bash test/native.sh
	bash test/driver.sh
	bash test/gpu-builtins.sh
	bash test/gpu-e2e.sh
