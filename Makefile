ANTLR_VERSION := 4.13.2
ANTLR_JAR ?= .tools/antlr-$(ANTLR_VERSION)-complete.jar
ANTLR_URL := https://www.antlr.org/download/antlr-$(ANTLR_VERSION)-complete.jar
GRAMMAR := lib/frontend/grammar/FETOR.g4
GEN_DIR := lib/frontend/gen
BUILD_DIR ?= build
BUILD_CONFIG ?= Release
CMAKE_ARGS ?=
JAVA ?= java
CURL ?= curl
CMAKE ?= cmake
CTEST ?= ctest

.PHONY: all build configure gen test

all: build

build: configure
	"$(CMAKE)" --build "$(BUILD_DIR)" --config "$(BUILD_CONFIG)" --parallel

test: build
	"$(CTEST)" --test-dir "$(BUILD_DIR)" -C "$(BUILD_CONFIG)" --output-on-failure --no-tests=error

configure: gen
	"$(CMAKE)" -S . -B "$(BUILD_DIR)" -DCMAKE_BUILD_TYPE="$(BUILD_CONFIG)" $(CMAKE_ARGS)

gen: $(ANTLR_JAR)
	"$(JAVA)" -jar "$(ANTLR_JAR)" -Dlanguage=Cpp -no-listener -Xexact-output-dir -o "$(GEN_DIR)" "$(GRAMMAR)"

$(ANTLR_JAR):
	"$(CURL)" --fail --location --create-dirs --output "$@" "$(ANTLR_URL)"
