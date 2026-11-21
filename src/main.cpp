#include <exception>
#include <fstream>
#include <iostream>
#include "antlr4-runtime.h"
#include "CACTLexer.h"
#include "CACTParser.h"
#include "semantic/checker.h"

class ErrorListener final : public antlr4::BaseErrorListener {
public:
    bool failed = false;
    void syntaxError(antlr4::Recognizer *, antlr4::Token *, size_t line,
                     size_t column, const std::string &message,
                     std::exception_ptr) override {
        failed = true;
        std::cerr << line << ':' << column + 1 << ": " << message << '\n';
    }
};

int main(int argc, char **argv) {
    const bool syntaxOnly = argc == 3 && std::string(argv[2]) == "--syntax-only";
    const bool emit = (argc == 3 || argc == 5) && std::string(argv[2]) == "-emit-IR" &&
                      (argc == 3 || std::string(argv[3]) == "-o");
    if (argc != 2 && !syntaxOnly && !emit) {
        std::cerr << "Usage: " << argv[0] << " <source.cact> [--syntax-only | -emit-IR [-o file]]\n";
        return 2;
    }
    std::ifstream source(argv[1], std::ios::binary);
    if (!source) {
        std::cerr << "Cannot open input: " << argv[1] << '\n';
        return 2;
    }
    try {
        antlr4::ANTLRInputStream input(source);
        CACTLexer lexer(&input);
        ErrorListener errors;
        lexer.removeErrorListeners();
        lexer.addErrorListener(&errors);
        antlr4::CommonTokenStream tokens(&lexer);
        // Read all tokens so even invalid trailing characters are checked.
        tokens.fill();
        if (errors.failed) return 1;
        CACTParser parser(&tokens);
        parser.removeErrorListeners();
        parser.addErrorListener(&errors);
        auto *unit = parser.compUnit();
        if (errors.failed || parser.getNumberOfSyntaxErrors() != 0) return 1;
        if (syntaxOnly) return 0;
        const auto ir = cact::compileUnit(unit);
        if (emit) {
            std::ofstream file;
            if (argc == 5) file.open(argv[4], std::ios::binary);
            std::ostream &out = argc == 5 ? file : std::cout;
            for (const auto &line : ir) out << line << '\n';
            out.flush();
            if (!out) throw std::runtime_error("cannot write IR");
        }
        return 0;
    } catch (const cact::SemanticError &error) {
        std::cerr << error.what() << '\n';
        return 1;
    } catch (const std::exception &error) {
        std::cerr << "Analysis failed: " << error.what() << '\n';
        return 2;
    }
}
