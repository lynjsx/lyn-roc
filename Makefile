# Lyn Roc: make, make test, make coverage, make check-demos, make clean; with SAN=1 the server is built with
# sanitizers in build/asan. The server is C; the platform (platform/*.roc) and the apps are Roc.
CC        ?= cc
SDK_INC   := $(shell xcrun --show-sdk-path 2>/dev/null)/usr/include
CFLAGS    := -O2 -std=c11 -Wall -Wextra -Wno-unused-parameter -Isrc $(if $(wildcard $(SDK_INC)/sqlite3.h),-I$(SDK_INC),)
LDFLAGS   := -lsqlite3 -lm -lpthread -ldl
CFLAGS    += $(shell echo 'int x;' | $(CC) -Werror -Wno-format-truncation -xc -c -o /dev/null - 2>/dev/null && echo -Wno-format-truncation)

O         := $(if $(SAN),build/asan,$(if $(COV),build/cov,build))
BIN       := $(if $(SAN)$(COV),$(O),bin)
ifdef SAN
SAN_FLAGS := -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined -DLYN_SAN
CFLAGS    := $(filter-out -O2,$(CFLAGS)) $(SAN_FLAGS)
endif
ifdef COV
SAN_FLAGS := -O1 -g -fprofile-instr-generate=$(CURDIR)/build/cov/raw/%4m%c.profraw -fcoverage-mapping $(if $(filter Darwin,$(shell uname -s)),,-mllvm -runtime-counter-relocation=true)
CFLAGS    := $(filter-out -O2,$(CFLAGS)) $(SAN_FLAGS)
endif

C_SRCS    := $(filter-out src/main.c src/lyn_bridge.c,$(wildcard src/*.c))
C_OBJS    := $(patsubst src/%.c,$(O)/obj/%.o,$(C_SRCS)) $(O)/obj/lyn_runtime_files.o
C_HDRS    := $(wildcard src/*.h)
RUNTIME   := $(sort $(shell find runtime/dist runtime/kit runtime/new runtime/make runtime/ui runtime/port -type f ! -name .DS_Store)) $(wildcard platform/*.roc)

.PHONY: all clean test coverage check-demos

all: $(BIN)/lynroc

$(O)/obj:
	@mkdir -p $(O)/obj $(BIN)

$(O)/obj/%.o: src/%.c $(C_HDRS) | $(O)/obj
	$(CC) $(CFLAGS) -c $< -o $@

# Between the server and the library that roc makes of an app; it goes into every app, so never with sanitizers
$(O)/bridge.o: src/lyn_bridge.c | $(O)/obj
	$(CC) -O2 -std=c11 -Wall -Wextra -fPIC -c $< -o $@

$(O)/embed: tools/embed.c | $(O)/obj
	$(CC) -O2 -std=c11 -Wall -Wextra $< -o $@

$(O)/obj/lyn_runtime_files.c: $(O)/embed $(O)/bridge.o $(RUNTIME)
	./$(O)/embed $(O)/bridge.o $(RUNTIME) > $@.tmp && mv $@.tmp $@

$(O)/obj/lyn_runtime_files.o: $(O)/obj/lyn_runtime_files.c src/lyn_runtime_files.h
	$(CC) $(CFLAGS) -c $< -o $@

$(O)/liblynroc.a: $(C_OBJS)
	rm -f $@
	ar rcs $@ $(C_OBJS)

$(BIN)/lynroc: src/main.c $(O)/liblynroc.a $(C_HDRS) | $(O)/obj
	$(CC) $(CFLAGS) src/main.c $(O)/liblynroc.a $(LDFLAGS) -o $@

$(O)/lyn_%_test: tests/run_%_tests.c $(O)/liblynroc.a $(C_HDRS) | $(O)/obj
	$(CC) $(CFLAGS) $< $(O)/liblynroc.a $(LDFLAGS) -o $@

C_TESTS   := $(patsubst tests/run_%_tests.c,$(O)/lyn_%_test,$(wildcard tests/run_*_tests.c))

# test_no_waste.mjs counts calls by a library in front of the server's, and a sanitizer has to be the first there: not with SAN=1
JS_TESTS  := $(filter-out $(if $(SAN),tests/test_no_waste.mjs),$(sort $(wildcard tests/test_*.mjs)))

# Runs everything, also after a failure, and fails at the end
test: all $(C_TESTS)
	@failed=; \
	for t in $(C_TESTS); do ./$$t || failed="$$failed $$t"; done; \
	for t in $(JS_TESTS); do LYNROC="$(CURDIR)/$(BIN)/lynroc" node $$t || failed="$$failed $$t"; done; \
	if [ -n "$$failed" ]; then echo "FAILED:$$failed"; exit 1; fi; echo "All tests passed"

# All tests with every process noting which lines ran; fails when fewer are reached than tools/coverage.mjs asks for
coverage:
	rm -rf build/cov/raw && mkdir -p build/cov/raw
	$(MAKE) COV=1 test
	node tools/coverage.mjs

check-demos: bin/lynroc
	for d in showcase site board kanban roster coop forum; do ./bin/lynroc check examples/$$d || exit 1; done

clean:
	rm -rf build bin/lynroc examples/*/.lyn-cache
