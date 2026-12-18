#include <exception>
#include <filesystem>
#include "rv64.h"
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
    bool syntaxOnly = false, emit = false;
    int level = 0;
    std::string path, output;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--syntax-only") syntaxOnly = true;
        else if (arg == "-emit-IR") emit = true;
        else if (arg == "-O0" || arg == "-O1" || arg == "-O2") level = arg[2] - '0';
        else if (arg == "-o" && i+1 < argc) output = argv[++i];
        else if (!arg.empty() && arg[0] != '-' && path.empty()) path = arg;
        else { std::cerr << "Invalid argument " << arg << '\n'; return 2; }
    }
    if (path.empty() || (syntaxOnly && (emit || !output.empty()))) {
        std::cerr << "Usage: compiler [-O0|-O1|-O2] input.cact [--syntax-only|-emit-IR] [-o file]\n";
        return 2;
    }
    std::ifstream source(path, std::ios::binary);
    if (!source) {
        std::cerr << "Cannot open input: " << path << '\n';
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
        const auto ir = cact::compileUnit(unit, !emit);
        if (!emit && output.empty())
            output = std::filesystem::path(path).filename().replace_extension(".s").string();
        auto assembly = emit ? std::string{} : cact::rv64(ir, level);
        std::ofstream file;
        if (!output.empty()) {
            if (std::filesystem::exists(output) && std::filesystem::equivalent(path, output))
                throw std::runtime_error("output aliases input");
            file.open(output, std::ios::binary);
        }
        std::ostream &out = output.empty() ? std::cout : file;
        if (emit) for (const auto &line : ir) out << line << '\n';
        else out << assembly;
        out.flush();
        if (!out) throw std::runtime_error("cannot write output");
        return 0;
    } catch (const cact::SemanticError &error) {
        std::cerr << error.what() << '\n';
        return 1;
    } catch (const std::exception &error) {
        std::cerr << "Analysis failed: " << error.what() << '\n';
        return 2;
    }
}
