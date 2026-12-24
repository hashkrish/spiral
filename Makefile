# Convenience wrapper around CMake; build rules live in CMakeLists.txt.
BUILD_DIR ?= build
PREFIX ?= /usr/local
ARGS ?=

.PHONY: all configure build test smoke run install clean help

all: build

configure:
	cmake -S . -B "$(BUILD_DIR)" -DCMAKE_INSTALL_PREFIX="$(PREFIX)"

build: configure
	cmake --build "$(BUILD_DIR)" --parallel

test: build
	ctest --test-dir "$(BUILD_DIR)" --output-on-failure

# Headless startup check: still running after 2 seconds (status 124) passes.
smoke: build
	env WLR_BACKENDS=headless WLR_RENDERER=pixman timeout 2 "$(BUILD_DIR)/spiral" --settings; test $$? -eq 124

run: build
	"$(BUILD_DIR)/spiral" $(ARGS)

install: build
	cmake --install "$(BUILD_DIR)"

clean:
	if [ -d "$(BUILD_DIR)" ]; then cmake --build "$(BUILD_DIR)" --target clean; fi

help:
	@echo "make [build]  Configure and compile into $(BUILD_DIR)/"
	@echo "make test     Build and run the tests"
	@echo "make smoke    Build and check headless startup"
	@echo "make run      Build and start Spiral (ARGS=\"--settings\")"
	@echo "make install  Install to PREFIX (default /usr/local)"
	@echo "make clean    Remove compiled outputs"
