#include "../c_codegen.hpp"
#include "../../lir/generator.hpp"
#include "../../frontend/parser/parser.hpp"
#include "../../frontend/semantics/semantic_analyzer.hpp"
#include "../../hir/generator.hpp"
#include <fstream>
#include <iostream>

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Использование: " << argv[0] << " <source.to> [-o output.c]\n";
        return 1;
    }

    std::string input_file = argv[1];
    std::string output_file;

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-o" && i + 1 < argc) {
            output_file = argv[++i];
        }
    }

    try {
        auto parse_res = to_lang::parse_file(input_file);
        if (!parse_res.success || !parse_res.root) {
            std::cerr << "Ошибка парсинга: " << parse_res.error_message << std::endl;
            return 1;
        }

        to_lang::SemanticAnalyzer analyzer;
        if (!analyzer.analyze(parse_res.root)) {
            std::cerr << "Семантическая ошибка при анализе " << input_file << std::endl;
            return 1;
        }

        to_lang::hir::HIRGenerator hir_gen;
        auto hir_unit = hir_gen.generate(parse_res.root);
        auto lir_unit = to_lang::lir::LIRGenerator::generate(hir_unit);
        std::string c_code = to_lang::backend::CCodeGenerator::generate_c(lir_unit);

        if (!output_file.empty()) {
            std::ofstream out(output_file);
            out << c_code;
            std::cout << "Код успешно сгенерирован в " << output_file << std::endl;
        } else {
            std::cout << c_code << std::endl;
        }

    } catch (const std::exception& ex) {
        std::cerr << "Ошибка: " << ex.what() << std::endl;
        return 1;
    }

    return 0;
}
