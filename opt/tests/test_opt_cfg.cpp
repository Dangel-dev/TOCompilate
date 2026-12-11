#include "../cfg_opt.hpp"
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

// Удаление недостижимого блока
void test_uce() {
    auto fn = std::make_shared<LIRFunction>("test_uce");

    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(42));
    fn->emit(Opcode::RET);
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "dead_block");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(100));
    fn->emit(Opcode::RET);

    bool changed = CFGOptimizer::optimize_function(fn);
    CHECK(changed);

    for (const auto& inst : fn->instructions) {
        if (inst.op == Opcode::LABEL) {
            CHECK(inst.label_target != "dead_block");
        }
        if (inst.src1.kind == Operand::Kind::IMM) {
            CHECK(inst.src1.imm_val != 100);
        }
    }

    std::cout << "[PASS] test_uce" << std::endl;
}

// Сворачивание условного перехода с константой
void test_constant_branch_folding() {
    auto fn = std::make_shared<LIRFunction>("test_const_branch");

    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_imm(1),
        Operand::none(),
        "target_then");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(0));
    fn->emit(Opcode::RET);
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "target_then");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(1));
    fn->emit(Opcode::RET);

    bool changed = CFGOptimizer::optimize_function(fn);
    CHECK(changed);

    bool has_imm_zero = false;
    for (const auto& inst : fn->instructions) {
        if (inst.op == Opcode::MOV &&
            inst.src1.kind == Operand::Kind::IMM &&
            inst.src1.imm_val == 0) {
            has_imm_zero = true;
        }
    }
    CHECK(!has_imm_zero);

    std::cout << "[PASS] test_constant_branch_folding" << std::endl;
}

// Сворачивание ложных константных переходов
void test_false_constant_branch_folding() {
    auto fn = std::make_shared<LIRFunction>("test_false_branch");

    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_imm(0),
        Operand::none(),
        "dead_then");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(11));
    fn->emit(Opcode::RET);
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "dead_then");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(99));
    fn->emit(Opcode::RET);

    bool changed = CFGOptimizer::optimize_function(fn);
    CHECK(changed);

    bool has_11 = false;
    bool has_99 = false;
    bool has_jnz = false;
    for (const auto& inst : fn->instructions) {
        if (inst.op == Opcode::JNZ) has_jnz = true;
        if (inst.op == Opcode::MOV && inst.src1.kind == Operand::Kind::IMM) {
            if (inst.src1.imm_val == 11) has_11 = true;
            if (inst.src1.imm_val == 99) has_99 = true;
        }
    }
    CHECK(!has_jnz);
    CHECK(has_11);
    CHECK(!has_99);

    std::cout << "[PASS] test_false_constant_branch_folding" << std::endl;
}

// Сворачивание константного cmp перед JNZ
void test_constant_cmp_branch_folding() {
    auto fn = std::make_shared<LIRFunction>("test_const_cmp");

    fn->emit(
        Opcode::CMP_LT,
        Operand::make_vreg(0),
        Operand::make_imm(5),
        Operand::make_imm(10));
    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(0),
        Operand::none(),
        "then_lbl");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(0));
    fn->emit(Opcode::RET);
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "then_lbl");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(77));
    fn->emit(Opcode::RET);

    bool changed = CFGOptimizer::optimize_function(fn);
    CHECK(changed);

    bool has_cmp = false;
    bool has_77 = false;
    bool has_zero = false;
    for (const auto& inst : fn->instructions) {
        if (inst.op == Opcode::CMP_LT) has_cmp = true;
        if (inst.op == Opcode::MOV && inst.src1.kind == Operand::Kind::IMM) {
            if (inst.src1.imm_val == 77) has_77 = true;
            if (inst.src1.imm_val == 0) has_zero = true;
        }
    }
    CHECK(!has_cmp);
    CHECK(has_77);
    CHECK(!has_zero);

    std::cout << "[PASS] test_constant_cmp_branch_folding" << std::endl;
}

// Слияние линейных блоков
void test_block_merging() {
    auto fn = std::make_shared<LIRFunction>("test_block_merge");

    fn->emit(Opcode::MOV, Operand::make_vreg(0), Operand::make_imm(1));
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "b2");
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "b2");
    fn->emit(Opcode::MOV, Operand::make_vreg(1), Operand::make_imm(2));
    fn->emit(Opcode::RET);

    bool changed = CFGOptimizer::optimize_function(fn);
    CHECK(changed);

    bool found_b2_label = false;
    bool found_jmp_b2 = false;
    for (const auto& inst : fn->instructions) {
        if (inst.op == Opcode::LABEL && inst.label_target == "b2") {
            found_b2_label = true;
        }
        if (inst.op == Opcode::JMP && inst.label_target == "b2") {
            found_jmp_b2 = true;
        }
    }
    CHECK(!found_b2_label);
    CHECK(!found_jmp_b2);

    std::cout << "[PASS] test_block_merging" << std::endl;
}

// Запрет опасного слияния блоков с JZ/JNZ
void test_merge_guards_conditional_branches() {
    // Последний блок кончается на JZ -> нельзя сливать с целью
    auto fn1 = std::make_shared<LIRFunction>("test_merge_guard_b1");
    fn1->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "target");
    fn1->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "target");
    fn1->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(1));
    fn1->emit(Opcode::RET);
    fn1->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "last");
    fn1->emit(
        Opcode::JZ,
        Operand::none(),
        Operand::make_vreg(0),
        Operand::none(),
        "target");

    std::vector<std::string> order1;
    auto blocks1 = CFGOptimizer::build_cfg_blocks(fn1, order1);
    CFGOptimizer::merge_linear_blocks(blocks1, order1);
    CHECK(blocks1.find("target") != blocks1.end());

    // b2 кончается JNZ с несмежным fallthrough -> не добавлять второй терминатор
    auto fn2 = std::make_shared<LIRFunction>("test_merge_guard_b2");
    fn2->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "b2");
    fn2->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "other");
    fn2->emit(Opcode::RET);
    fn2->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "b2");
    fn2->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(0),
        Operand::none(),
        "other");
    fn2->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "fall");
    fn2->emit(Opcode::RET);

    std::vector<std::string> order2;
    auto blocks2 = CFGOptimizer::build_cfg_blocks(fn2, order2);
    CFGOptimizer::merge_linear_blocks(blocks2, order2);
    for (const auto& [_, bb] : blocks2) {
        int terms = 0;
        for (const auto& ins : bb.instructions) {
            if (ins.op == Opcode::JMP || ins.op == Opcode::JZ ||
                ins.op == Opcode::JNZ || ins.op == Opcode::RET) {
                ++terms;
            }
        }
        CHECK(terms <= 1);
    }

    std::cout << "[PASS] test_merge_guards_conditional_branches" << std::endl;
}

// Защита от висячих меток и nullptr
void test_reachability_and_nullptr() {
    std::unordered_map<std::string, CFGBlock> blocks;
    CFGBlock entry;
    entry.label = "entry";
    entry.successors.push_back("missing_lbl");
    blocks["entry"] = entry;

    CFGOptimizer::compute_reachability("entry", blocks);
    CHECK(blocks.size() == 1);
    CHECK(blocks["entry"].is_reachable);
    CHECK(!CFGOptimizer::optimize_unit(nullptr));

    std::cout << "[PASS] test_reachability_and_nullptr" << std::endl;
}

// Удаление мёртвого кода после терминатора
void test_dead_code_after_terminator() {
    auto fn = std::make_shared<LIRFunction>("test_dead_code_terminator");

    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(42));
    fn->emit(Opcode::RET);
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(999));
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R1), Operand::make_imm(888));

    bool changed = CFGOptimizer::optimize_function(fn);
    CHECK(changed);

    for (const auto& inst : fn->instructions) {
        if (inst.src1.kind == Operand::Kind::IMM) {
            CHECK(inst.src1.imm_val != 999);
            CHECK(inst.src1.imm_val != 888);
        }
    }

    std::cout << "[PASS] test_dead_code_after_terminator" << std::endl;
}

// Подряд идущие метки (пустой блок)
void test_consecutive_labels() {
    auto fn = std::make_shared<LIRFunction>("test_consec_labels");

    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(0),
        Operand::none(),
        "L1");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(1));
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "L2");
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "L1");
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "L2");
    fn->emit(Opcode::RET);

    CFGOptimizer::optimize_function(fn);

    bool has_l1 = false;
    bool has_l2 = false;
    for (const auto& inst : fn->instructions) {
        if (inst.op == Opcode::LABEL && inst.label_target == "L1") {
            has_l1 = true;
        }
        if (inst.op == Opcode::LABEL && inst.label_target == "L2") {
            has_l2 = true;
        }
    }
    CHECK(has_l1);
    CHECK(has_l2);

    std::cout << "[PASS] test_consecutive_labels" << std::endl;
}

// Сохранение цикла while в fibonacci.to
void test_fibonacci_cfg_opt_preserves_loop() {
    auto parse_res = parse_file("examples/fibonacci.to");
    CHECK(parse_res.success && parse_res.root != nullptr);

    SemanticAnalyzer sem;
    bool sem_ok = sem.analyze(parse_res.root);
    CHECK(sem_ok);

    hir::HIRGenerator hir_gen;
    auto hir_unit = hir_gen.generate(parse_res.root);
    auto lir_unit = LIRGenerator::generate(hir_unit);

    LocalOptimizer::optimize_unit(lir_unit);
    CFGOptimizer::optimize_unit(lir_unit);
    LocalOptimizer::optimize_unit(lir_unit);

    bool found_while_cond = false;
    bool found_while_body = false;
    bool found_back_edge = false;
    bool found_ret = false;
    for (const auto& fn : lir_unit->functions) {
        if (fn->name == "fibonacci") {
            for (const auto& inst : fn->instructions) {
                if (inst.op == Opcode::LABEL) {
                    if (inst.label_target.find("while_cond") !=
                        std::string::npos) {
                        found_while_cond = true;
                    }
                    if (inst.label_target.find("while_body") !=
                        std::string::npos) {
                        found_while_body = true;
                    }
                }
                if (inst.op == Opcode::JMP &&
                    inst.label_target.find("while_cond") !=
                    std::string::npos) {
                    found_back_edge = true;
                }
                if (inst.op == Opcode::RET) {
                    found_ret = true;
                }
            }
        }
    }
    CHECK(found_while_cond);
    CHECK(found_while_body);
    CHECK(found_back_edge);
    CHECK(found_ret);

    std::cout << "[PASS] test_fibonacci_cfg_opt_preserves_loop" << std::endl;
}

int main() {
    std::cout << "Running Control Flow Optimizations Tests..." << std::endl;
    test_uce();
    test_constant_branch_folding();
    test_false_constant_branch_folding();
    test_constant_cmp_branch_folding();
    test_block_merging();
    test_merge_guards_conditional_branches();
    test_reachability_and_nullptr();
    test_dead_code_after_terminator();
    test_consecutive_labels();
    test_fibonacci_cfg_opt_preserves_loop();
    std::cout << "All Control Flow tests passed!" << std::endl;
    return 0;
}
