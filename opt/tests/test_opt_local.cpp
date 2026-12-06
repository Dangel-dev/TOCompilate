#include "../local_opt.hpp"
#include "../../frontend/parser/parser.hpp"
#include "../../frontend/semantics/semantic_analyzer.hpp"
#include "../../hir/generator.hpp"
#include "../../lir/generator.hpp"
#include <cstdlib>
#include <iostream>

using namespace to_lang;
using namespace to_lang::lir;
using namespace to_lang::opt;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::cerr << "CHECK failed: " << #cond \
                << " at line " << __LINE__ << "\n"; \
            std::abort(); \
        } \
    } while (0)

// Тест константной свёртки
void test_constant_folding() {
    std::unordered_map<int, int64_t> const_map = {{0, 20}, {1, 30}};

    // v2 = add v0, v1 (20 + 30 -> 50)
    Instruction add_inst{Opcode::ADD, Operand::make_vreg(2), Operand::make_vreg(0), Operand::make_vreg(1), "", ""};
    bool changed = LocalOptimizer::fold_and_simplify(add_inst, const_map);

    CHECK(changed);
    CHECK(add_inst.op == Opcode::MOV);
    CHECK(add_inst.src1.kind == Operand::Kind::IMM);
    CHECK(add_inst.src1.imm_val == 50);

    // v3 = mul v0, v1 (20 * 30 -> 600)
    Instruction mul_inst{Opcode::MUL, Operand::make_vreg(3), Operand::make_vreg(0), Operand::make_vreg(1), "", ""};
    changed = LocalOptimizer::fold_and_simplify(mul_inst, const_map);
    CHECK(changed);
    CHECK(mul_inst.op == Opcode::MOV);
    CHECK(mul_inst.src1.imm_val == 600);

    // v4 = cmp_lt v0, v1 (20 < 30 -> 1)
    Instruction cmp_inst{Opcode::CMP_LT, Operand::make_vreg(4), Operand::make_vreg(0), Operand::make_vreg(1), "", ""};
    changed = LocalOptimizer::fold_and_simplify(cmp_inst, const_map);
    CHECK(changed);
    CHECK(cmp_inst.op == Opcode::MOV);
    CHECK(cmp_inst.src1.imm_val == 1);

    std::cout << "[PASS] test_constant_folding" << std::endl;
}

// Тест алгебраических тождеств и понижения силы операций
void test_algebraic_simplifications() {
    std::unordered_map<int, int64_t> const_map = {{10, 0}, {11, 1}, {12, 4}};

    // X + 0 -> X
    Instruction add_zero{Opcode::ADD, Operand::make_vreg(2), Operand::make_vreg(1), Operand::make_vreg(10), "", ""};
    bool s1 = LocalOptimizer::fold_and_simplify(add_zero, const_map);
    CHECK(s1);
    CHECK(add_zero.op == Opcode::MOV);
    CHECK(add_zero.src1.vreg_id == 1);

    // X * 0 -> 0
    Instruction mul_zero{Opcode::MUL, Operand::make_vreg(2), Operand::make_vreg(1), Operand::make_vreg(10), "", ""};
    bool s2 = LocalOptimizer::fold_and_simplify(mul_zero, const_map);
    CHECK(s2);
    CHECK(mul_zero.op == Opcode::MOV);
    CHECK(mul_zero.src1.kind == Operand::Kind::IMM);
    CHECK(mul_zero.src1.imm_val == 0);

    // X * 1 -> X
    Instruction mul_one{Opcode::MUL, Operand::make_vreg(2), Operand::make_vreg(1), Operand::make_vreg(11), "", ""};
    bool s3 = LocalOptimizer::fold_and_simplify(mul_one, const_map);
    CHECK(s3);
    CHECK(mul_one.op == Opcode::MOV);
    CHECK(mul_one.src1.vreg_id == 1);

    // X - X -> 0
    Instruction sub_self{Opcode::SUB, Operand::make_vreg(2), Operand::make_vreg(1), Operand::make_vreg(1), "", ""};
    bool s4 = LocalOptimizer::fold_and_simplify(sub_self, const_map);
    CHECK(s4);
    CHECK(sub_self.op == Opcode::MOV);
    CHECK(sub_self.src1.imm_val == 0);

    // X * 4 -> X << 2 (понижение силы)
    Instruction mul_pow2{Opcode::MUL, Operand::make_vreg(2), Operand::make_vreg(1), Operand::make_vreg(12), "", ""};
    bool s5 = LocalOptimizer::fold_and_simplify(mul_pow2, const_map);
    CHECK(s5);
    CHECK(mul_pow2.op == Opcode::SHL);
    CHECK(mul_pow2.src2.kind == Operand::Kind::IMM);
    CHECK(mul_pow2.src2.imm_val == 2);

    std::cout << "[PASS] test_algebraic_simplifications" << std::endl;
}

// Тест распространения констант и копий внутри блока
void test_constant_and_copy_propagation() {
    std::vector<Instruction> block = {
        // v0 = 5
        {Opcode::MOV, Operand::make_vreg(0), Operand::make_imm(5), Operand::none(), "", ""},
        // v1 = v0
        {Opcode::MOV, Operand::make_vreg(1), Operand::make_vreg(0), Operand::none(), "", ""},
        // v2 = add v1, 10 -> должно свернуться в v2 = 15!
        {Opcode::ADD, Operand::make_vreg(2), Operand::make_vreg(1), Operand::make_imm(10), "", ""},
        // r0 = mov v2 (сохранение результата)
        {Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_vreg(2), Operand::none(), "", ""}
    };

    std::unordered_map<int, int64_t> const_map;
    std::unordered_map<int, int> copy_map;

    bool changed = LocalOptimizer::propagate_constants(block, const_map, copy_map);
    CHECK(changed);

    // v2 = add v1, 10 должен превратиться в mov v2, 15
    CHECK(block[2].op == Opcode::MOV);
    CHECK(block[2].src1.kind == Operand::Kind::IMM);
    CHECK(block[2].src1.imm_val == 15);

    std::cout << "[PASS] test_constant_and_copy_propagation" << std::endl;
}

// Тест локального удаления мертвого кода (DCE)
void test_local_dce() {
    std::vector<Instruction> block = {
        // Мертвые вычисления (v0 и v1 никем не читаются далее)
        {Opcode::MOV, Operand::make_vreg(0), Operand::make_imm(100), Operand::none(), "", ""},
        {Opcode::ADD, Operand::make_vreg(1), Operand::make_vreg(0), Operand::make_imm(50), "", ""},
        // Живая инструкция (сайд-эффект: запись в r0)
        {Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(42), Operand::none(), "", ""},
        // Терминатор
        {Opcode::RET, Operand::none(), Operand::none(), Operand::none(), "", ""}
    };

    bool removed = LocalOptimizer::eliminate_dead_code(block);
    CHECK(removed);

    // Должны остаться только r0 = 42 и ret
    CHECK(block.size() == 2);
    CHECK(block[0].dst.reg == RegID::R0);
    CHECK(block[1].op == Opcode::RET);

    std::cout << "[PASS] test_local_dce" << std::endl;
}

// Тест сохранения сайд-эффектов (CALL и STORE не удаляются)
void test_dce_preserves_side_effects() {
    std::vector<Instruction> block = {
        // STORE [sp - 8], bp (память)
        {Opcode::STORE, Operand::make_mem(RegID::SP, -8), Operand::make_reg(RegID::BP), Operand::none(), "", ""},
        // CALL dummy_func (вызов функции)
        {Opcode::CALL, Operand::none(), Operand::none(), Operand::none(), "dummy_func", ""},
        // Неиспользуемое вычисление
        {Opcode::MOV, Operand::make_vreg(99), Operand::make_imm(777), Operand::none(), "", ""},
        // RET
        {Opcode::RET, Operand::none(), Operand::none(), Operand::none(), "", ""}
    };

    LocalOptimizer::eliminate_dead_code(block);

    // v99 = 777 должно быть удалено, а STORE и CALL сохранены!
    CHECK(block.size() == 3);
    CHECK(block[0].op == Opcode::STORE);
    CHECK(block[1].op == Opcode::CALL);
    CHECK(block[2].op == Opcode::RET);

    std::cout << "[PASS] test_dce_preserves_side_effects" << std::endl;
}

// Сквозной тест оптимизации всей функции
void test_full_function_optimization() {
    auto fn = std::make_shared<LIRFunction>("opt_sample");

    // Исходный код:
    // v0 = 10
    // v1 = 20
    // v2 = add v0, v1       ; -> 30
    // v3 = mul v2, 0        ; -> 0
    // v4 = add v2, 5        ; -> 35
    // r0 = mov v4           ; живой результат (35)
    // ret

    fn->emit(Opcode::MOV, Operand::make_vreg(0), Operand::make_imm(10));
    fn->emit(Opcode::MOV, Operand::make_vreg(1), Operand::make_imm(20));
    fn->emit(Opcode::ADD, Operand::make_vreg(2), Operand::make_vreg(0), Operand::make_vreg(1));
    fn->emit(Opcode::MUL, Operand::make_vreg(3), Operand::make_vreg(2), Operand::make_imm(0));
    fn->emit(Opcode::ADD, Operand::make_vreg(4), Operand::make_vreg(2), Operand::make_imm(5));
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_vreg(4));
    fn->emit(Opcode::RET);

    size_t before_count = fn->instructions.size();

    bool changed = LocalOptimizer::optimize_function(fn);
    CHECK(changed);

    // v3 = mul v2, 0 было мертвым и удалено
    // r0 получает сразу 35
    size_t after_count = fn->instructions.size();
    CHECK(after_count < before_count);

    bool found_r0 = false;
    for (const auto& inst : fn->instructions) {
        if (inst.op == Opcode::MOV && inst.dst.kind == Operand::Kind::REG && inst.dst.reg == RegID::R0) {
            found_r0 = true;
            CHECK(inst.src1.imm_val == 35);
        }
    }
    CHECK(found_r0);

    std::cout << "[PASS] test_full_function_optimization" << std::endl;
}

// Тест инвалидации const_map и copy_map при перезаписи регистра
void test_invalidation_on_overwrite() {
    std::vector<Instruction> block = {
        // v0 = 10
        {Opcode::MOV, Operand::make_vreg(0), Operand::make_imm(10), Operand::none(), "", ""},
        // v1 = v0
        {Opcode::MOV, Operand::make_vreg(1), Operand::make_vreg(0), Operand::none(), "", ""},
        // v0 = add r0, 1 (перезапись v0 неконстантным значением)
        {Opcode::ADD, Operand::make_vreg(0), Operand::make_reg(RegID::R0), Operand::make_imm(1), "", ""},
        // v2 = add v0, v1 -> v0 уже НЕ 10, а v1 по-прежнему ссылается на старое значение (10)!
        {Opcode::ADD, Operand::make_vreg(2), Operand::make_vreg(0), Operand::make_vreg(1), "", ""},
        {Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_vreg(2), Operand::none(), "", ""}
    };

    std::unordered_map<int, int64_t> const_map;
    std::unordered_map<int, int> copy_map;
    LocalOptimizer::propagate_constants(block, const_map, copy_map);

    // Вторая инструкция v1 = v0 получила 10, а v2 = add v0, 10 не должна свернуться в 20
    CHECK(block[3].op == Opcode::ADD);
    CHECK(block[3].src1.kind == Operand::Kind::REG && block[3].src1.vreg_id == 0);
    CHECK(block[3].src2.kind == Operand::Kind::IMM && block[3].src2.imm_val == 10);

    std::cout << "[PASS] test_invalidation_on_overwrite" << std::endl;
}

// Тест сохранения межблочных живых регистров и адреса STORE
void test_interblock_liveness_and_store_addr() {
    auto fn = std::make_shared<LIRFunction>("interblock_live");
    fn->emit(Opcode::MOV, Operand::make_vreg(0), Operand::make_reg(RegID::R0));
    fn->emit(Opcode::MOV, Operand::make_vreg(1), Operand::make_reg(RegID::R1));
    fn->emit(Opcode::JNZ, Operand::none(), Operand::make_vreg(1), Operand::none(), "then_lbl");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(0));
    fn->emit(Opcode::RET);
    fn->emit(Opcode::LABEL, Operand::none(), Operand::none(), Operand::none(), "then_lbl");
    // STORE в адрес, хранящийся в v0, со значением 7
    fn->emit(Opcode::STORE, Operand::make_vreg(0), Operand::make_imm(7));
    fn->emit(Opcode::RET);

    LocalOptimizer::optimize_function(fn);

    // v0 жив на выходе из entry и используется как адрес в STORE: не должен удаляться!
    bool has_v0_def = false;
    bool has_store_v0 = false;
    for (const auto& inst : fn->instructions) {
        if (inst.op == Opcode::MOV && inst.dst.kind == Operand::Kind::REG && inst.dst.vreg_id == 0) {
            has_v0_def = true;
        }
        if (inst.op == Opcode::STORE && inst.dst.kind == Operand::Kind::REG && inst.dst.vreg_id == 0) {
            has_store_v0 = true;
        }
    }
    CHECK(has_v0_def);
    CHECK(has_store_v0);

    std::cout << "[PASS] test_interblock_liveness_and_store_addr" << std::endl;
}

// Тест локальной оптимизации реальной программы fibonacci.to
void test_fibonacci_local_opt() {
    auto parse_res = parse_file("examples/fibonacci.to");
    CHECK(parse_res.success && parse_res.root != nullptr);

    SemanticAnalyzer sem;
    bool sem_ok = sem.analyze(parse_res.root);
    CHECK(sem_ok);

    hir::HIRGenerator hir_gen;
    auto hir_unit = hir_gen.generate(parse_res.root);
    auto lir_unit = LIRGenerator::generate(hir_unit);

    size_t before = 0;
    for (const auto& f : lir_unit->functions) before += f->instructions.size();

    bool changed = LocalOptimizer::optimize_unit(lir_unit);
    CHECK(changed);

    size_t after = 0;
    for (const auto& f : lir_unit->functions) after += f->instructions.size();
    CHECK(after < before);

    // Проверяем, что цикл while в fibonacci сохранил все метки и ветвления
    bool has_while_cond = false;
    for (const auto& f : lir_unit->functions) {
        if (f->name == "fibonacci") {
            for (const auto& inst : f->instructions) {
                if (inst.op == Opcode::LABEL && inst.label_target.find("while_cond") != std::string::npos) {
                    has_while_cond = true;
                }
            }
        }
    }
    CHECK(has_while_cond);

    std::cout << "[PASS] test_fibonacci_local_opt (" << before << " -> " << after << " instrs)" << std::endl;
}

int main() {
    std::cout << "Running Lab 07 Local Optimizations Tests..." << std::endl;
    test_constant_folding();
    test_algebraic_simplifications();
    test_constant_and_copy_propagation();
    test_local_dce();
    test_dce_preserves_side_effects();
    test_full_function_optimization();
    test_invalidation_on_overwrite();
    test_interblock_liveness_and_store_addr();
    test_fibonacci_local_opt();
    std::cout << "All Lab 07 Local Optimizations tests passed!" << std::endl;
    return 0;
}
