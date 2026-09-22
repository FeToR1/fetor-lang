ANTLR_VERSION := 4.13.2
ANTLR_JAR ?= .tools/antlr-$(ANTLR_VERSION)-complete.jar
ANTLR_URL := https://www.antlr.org/download/antlr-$(ANTLR_VERSION)-complete.jar
GRAMMAR := lib/frontend/grammar/FETOR.g4
GEN_DIR := lib/frontend/gen

.PHONY: gen

gen: $(ANTLR_JAR)
	java -jar "$(ANTLR_JAR)" -Dlanguage=Cpp -visitor -no-listener -Xexact-output-dir -o "$(GEN_DIR)" "$(GRAMMAR)"

$(ANTLR_JAR):
	curl --fail --location --create-dirs --output "$@" "$(ANTLR_URL)"
