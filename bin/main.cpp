#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "fetor/dot.h"
#include "fetor/parse.h"

int main(int argc, char* argv[]) {
    if (argc != 3) {
        std::cerr << "Usage: fetor <input.fed> <output.dot>\n";
        return 1;
    }

    std::ifstream input(argv[1], std::ios::binary);
    if (!input) {
        std::cerr << "Cannot open input file: " << argv[1] << '\n';
        return 1;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (input.bad()) {
        std::cerr << "Cannot read input file: " << argv[1] << '\n';
        return 1;
    }

    fetor::ParseResult result = fetor::parse(buffer.str());
    for (const auto& error : result.errors) {
        std::cerr << argv[1] << ':' << error.line << ':' << error.column + 1
                  << ": " << error.message << '\n';
    }
    if (!result.tree) return 1;
    std::ofstream output(argv[2]);
    if (!output) {
        std::cerr << "Cannot open output file: " << argv[2] << '\n';
        return 1;
    }
    fetor::writeDot(*result.tree, output);
    if (!output) {
        std::cerr << "Cannot write output file: " << argv[2] << '\n';
        return 1;
    }
    return result.errors.empty() ? 0 : 1;
}
