//
// Created by dangel on 13.12.2026.
//

#ifndef TOC_OPT_INLINE_OPT_HPP
#define TOC_OPT_INLINE_OPT_HPP

#include "../lir/lir.hpp"
#include <cstddef>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace to_lang::opt {

    // Параметры эвристики подстановки
    struct InlineConfig {
        size_t max_callee_size{30};
        size_t max_caller_size{200};
    };

    // Граф вызовов модуля
    struct CallGraph {
        std::vector<std::string> nodes;
        std::unordered_map<
            std::string,
            std::unordered_set<std::string>> callees;
    };

    // Межпроцедурная inline-подстановка функций
    class InlineOptimizer {
    public:
        // Число операций без LABEL
        static size_t count_operations(const lir::LIRFunctionPtr& fn);

        // Построение графа вызовов
        static CallGraph build_call_graph(
            const lir::LIRTranslationUnitPtr& unit);

        // Поиск рекурсивных функций
        static std::unordered_set<std::string> find_recursive_functions(
            const CallGraph& cg);

        // Запуск inline-подстановки для модуля
        static bool optimize_unit(
            lir::LIRTranslationUnitPtr unit,
            const InlineConfig& config = {});

    private:
        // Порядок обхода снизу вверх
        static std::vector<std::string> compute_bottom_up_order(
            const CallGraph& cg);

        // Подстановка callee на место вызова
        static bool inline_call_site(
            const lir::LIRFunctionPtr& caller,
            size_t call_idx,
            const lir::LIRFunctionPtr& callee,
            int site_id);
    };

} // namespace to_lang::opt

#endif // TOC_OPT_INLINE_OPT_HPP
