#include "../local_opt.hpp"
#include "../cfg_opt.hpp"
#include "../loop_opt.hpp"
#include "../inline_opt.hpp"
#include "../../frontend/parser/parser.hpp"
#include "../../frontend/semantics/semantic_analyzer.hpp"
#include "../../hir/generator.hpp"
#include "../../lir/generator.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {

    struct FuncStat {
        std::string name;
        size_t before;
        size_t after;
    };

    void print_usage(const char* prog) {
        std::cerr << "Использование: " << prog
                  << " <source.to> [--inline-max-callee N] [--inline-max-caller M] [--no-inline] [--after] [--save [prefix]]\n";
    }

} // namespace

int main(int argc, char* argv[]) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    std::string filename;
    to_lang::opt::InlineConfig inline_cfg;
    bool enable_inline = true;
    bool only_after = false;
    bool save_files = false;
    std::string save_prefix = "opt";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "--inline-max-callee" || arg == "--inline-n") && i + 1 < argc) {
            inline_cfg.max_callee_size = std::stoull(argv[++i]);
        } else if ((arg == "--inline-max-caller" || arg == "--inline-m") && i + 1 < argc) {
            inline_cfg.max_caller_size = std::stoull(argv[++i]);
        } else if (arg == "--no-inline") {
            enable_inline = false;
        } else if (arg == "--after") {
            only_after = true;
        } else if (arg == "--save") {
            save_files = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                save_prefix = argv[++i];
            }
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else if (filename.empty()) {
            filename = arg;
        } else {
            std::cerr << "Неизвестный аргумент: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    if (filename.empty()) {
        print_usage(argv[0]);
        return 1;
    }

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

        std::vector<FuncStat> stats;
        stats.reserve(lir_unit->functions.size());
        size_t before_total = 0;
        for (const auto& fn : lir_unit->functions) {
            stats.push_back({fn->name, fn->instructions.size(), 0});
            before_total += fn->instructions.size();
        }
        std::string lir_before = lir_unit->to_string();

        // Конвейер оптимизаций: Local -> Inline(N, M) -> Local -> CFG -> Loop(LICM) -> Local
        to_lang::opt::LocalOptimizer::optimize_unit(lir_unit);
        if (enable_inline) {
            to_lang::opt::InlineOptimizer::optimize_unit(lir_unit, inline_cfg);
            to_lang::opt::LocalOptimizer::optimize_unit(lir_unit);
        }
        to_lang::opt::CFGOptimizer::optimize_unit(lir_unit);
        to_lang::opt::LoopOptimizer::optimize_unit(lir_unit);
        to_lang::opt::LocalOptimizer::optimize_unit(lir_unit);

        size_t after_total = 0;
        for (size_t i = 0; i < lir_unit->functions.size(); ++i) {
            stats[i].after = lir_unit->functions[i]->instructions.size();
            after_total += stats[i].after;
        }
        std::string lir_after = lir_unit->to_string();

        std::cout << "; Файл: " << filename << "\n";
        if (enable_inline) {
            std::cout << "; Inline: включён (N=" << inline_cfg.max_callee_size
                      << ", M=" << inline_cfg.max_caller_size << ")\n";
        } else {
            std::cout << "; Inline: отключён\n";
        }
        std::cout << "; Оптимизация по функциям:\n";
        for (const auto& st : stats) {
            long long delta = static_cast<long long>(st.after) - static_cast<long long>(st.before);
            std::cout << ";   @" << st.name << ": " << st.before << " -> " << st.after
                      << " (" << (delta >= 0 ? "+" : "") << delta << ")\n";
        }
        long long total_delta = static_cast<long long>(after_total) - static_cast<long long>(before_total);
        std::cout << "; Итого инструкций: " << before_total << " -> " << after_total
                  << " (" << (total_delta >= 0 ? "+" : "") << total_delta << ")\n\n";

        if (save_files) {
            std::string before_path = save_prefix + "_before.lir";
            std::string after_path = save_prefix + "_after.lir";
            {
                std::ofstream out_before(before_path);
                out_before << lir_before;
            }
            {
                std::ofstream out_after(after_path);
                out_after << lir_after;
            }
            std::cout << "; Сохранено для сравнения: " << before_path << " и " << after_path << "\n\n";
        }

        if (!only_after) {
            std::cout << "=== LIR ДО ОПТИМИЗАЦИИ ===\n" << lir_before << "\n";
        }
        std::cout << "=== LIR ПОСЛЕ ОПТИМИЗАЦИИ ===\n" << lir_after << std::endl;

    } catch (const std::exception& ex) {
        std::cerr << "Ошибка: " << ex.what() << std::endl;
        return 1;
    }

    return 0;
}
