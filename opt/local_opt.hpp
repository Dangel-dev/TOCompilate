//
// Created by dangel on 30.11.2026.
//

#ifndef TOC_LOCAL_OPT_HPP
#define TOC_LOCAL_OPT_HPP

#include "../lir/lir.hpp"
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace to_lang::opt {

    // Класс локальных оптимизаций на уровне базового блока LIR
    class LocalOptimizer {
    public:
        // Запуск всех локальных оптимизаций над функцией LIR
        static bool optimize_function(lir::LIRFunctionPtr fn);

        // Запуск всех локальных оптимизаций над модулем LIR
        static bool optimize_unit(lir::LIRTranslationUnitPtr unit);

        // Сворачивание констант и алгебраические упрощения для одной инструкции
        static bool fold_and_simplify(lir::Instruction& inst,
                                      const std::unordered_map<int, int64_t>& const_map);

        // Распространение констант и копий внутри базового блока
        static bool propagate_constants(std::vector<lir::Instruction>& instrs,
                                        std::unordered_map<int, int64_t>& const_map,
                                        std::unordered_map<int, int>& copy_map);

        // Локальное удаление мертвого кода (DCE)
        static bool eliminate_dead_code(std::vector<lir::Instruction>& instrs,
                                        const std::unordered_set<int>& live_out = {});

    private:
        // Проверка: имеет ли инструкция обязательные побочные эффекты
        static bool has_side_effects(const lir::Instruction& inst);

        // Проверка: является ли операнд константой
        static std::optional<int64_t> resolve_const(const lir::Operand& op,
                                                    const std::unordered_map<int, int64_t>& const_map);
    };

} // namespace to_lang::opt

#endif // TOC_LOCAL_OPT_HPP

