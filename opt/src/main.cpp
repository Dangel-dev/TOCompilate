#include "../local_opt.hpp"
#include "../cfg_opt.hpp"
#include "../../frontend/parser/parser.hpp"
#include "../../frontend/semantics/semantic_analyzer.hpp"
#include "../../hir/generator.hpp"
#include "../../lir/generator.hpp"
#include <iostream>

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Использование: " << argv[0] << " <source.to> [--stats]\n";
        return 1;
    }

    std::string filename = argv[1];

    try {
        auto parse_res = to_lang::parse_file(filename);
        if (!parse_res.success || !parse_res.root) {
            std::cerr << "Ошибка парсинга: " << parse_res.error_message << std::endl;
            return 1;
        }

        to_lang::SemanticAnalyzer analyzer;
        if (!analyzer.analyze(parse_res.root)) {
            std::cerr << "Семантическая ошибка при анализе " << filename << std::endl;
            return 1;
        }

        to_lang::hir::HIRGenerator hir_gen;
        auto hir_unit = hir_gen.generate(parse_res.root);
        auto lir_unit = to_lang::lir::LIRGenerator::generate(hir_unit);

        size_t before_count = 0;
        for (const auto& fn : lir_unit->functions) {
            before_count += fn->instructions.size();
        }

        // Конвейер локальных и CFG-оптимизаций
        to_lang::opt::LocalOptimizer::optimize_unit(lir_unit);
        to_lang::opt::CFGOptimizer::optimize_unit(lir_unit);
        to_lang::opt::LocalOptimizer::optimize_unit(lir_unit);

        size_t after_count = 0;
        for (const auto& fn : lir_unit->functions) {
            after_count += fn->instructions.size();
        }

        std::cout << "; Результат оптимизаций\n";
        std::cout << "; Инструкций до:   " << before_count << "\n";
        std::cout << "; Инструкций после: " << after_count << "\n";
        std::cout << "; Удалено:          " << (before_count > after_count ? (before_count - after_count) : 0) << "\n\n";

        std::cout << lir_unit->to_string() << std::endl;

    } catch (const std::exception& ex) {
        std::cerr << "Ошибка: " << ex.what() << std::endl;
        return 1;
    }

    return 0;
}
