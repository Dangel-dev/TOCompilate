#include "../c_codegen.hpp"
#include "../runtime/to_runtime.h"
#include "../../lir/generator.hpp"
#include "../../frontend/parser/parser.hpp"
#include "../../frontend/semantics/semantic_analyzer.hpp"
#include "../../hir/generator.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

using namespace to_lang;
using namespace to_lang::backend;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::cerr << "CHECK failed: " << #cond \
                << " at line " << __LINE__ << "\n"; \
            std::abort(); \
        } \
    } while (0)

// Тест макросов псевдоассемблера в рантайме
void test_runtime_macros() {
    R_MOV(r[0], 100);
    R_MOV(r[1], 25);

    R_ADD(r[2], r[0], r[1]);
    CHECK(r[2] == 125);

    R_SUB(r[3], r[0], r[1]);
    CHECK(r[3] == 75);

    R_MUL(r[4], r[0], r[1]);
    CHECK(r[4] == 2500);

    R_DIV(r[5], r[0], r[1]);
    CHECK(r[5] == 4);

    R_DIV(r[5], (uint64_t)(int64_t)-10, 2);
    CHECK((int64_t)r[5] == -5);

    R_MOD(r[6], r[0], 30);
    CHECK(r[6] == 10);

    R_MOD(r[6], (uint64_t)(int64_t)-10, 3);
    CHECK((int64_t)r[6] == -1);

    R_CMP_EQ(r[7], r[0], 100);
    CHECK(r[7] == 1);

    R_CMP_LT(r[8], r[1], r[0]);
    CHECK(r[8] == 1);

    uint64_t dummy_cell = 0;
    R_STORE(&dummy_cell, 8888);
    R_LOAD(r[9], &dummy_cell);
    CHECK(r[9] == 8888);

    R_ADDR(r[10], dummy_cell);
    CHECK(r[10] == reinterpret_cast<uint64_t>(&dummy_cell));

    std::cout << "[PASS] test_runtime_macros" << std::endl;
}

// Тест инвариантов сгенерированного Си-кода
void test_c_code_invariants() {
    auto parse_res = parse_file("examples/fibonacci.to");
    CHECK(parse_res.success && parse_res.root != nullptr);

    SemanticAnalyzer analyzer;
    bool sem_ok = analyzer.analyze(parse_res.root);
    CHECK(sem_ok);

    hir::HIRGenerator hir_gen;
    auto hir_unit = hir_gen.generate(parse_res.root);
    auto lir_unit = lir::LIRGenerator::generate(hir_unit);

    std::string c_code = CCodeGenerator::generate_c(lir_unit);

    CHECK(c_code.find("#include \"to_runtime.h\"") != std::string::npos);
    CHECK(c_code.find("void to_func_fibonacci(void)") != std::string::npos);
    CHECK(c_code.find("void to_func_factorial(void)") != std::string::npos);
    CHECK(c_code.find("void to_func_main(void)") != std::string::npos);
    CHECK(c_code.find("g_const_") != std::string::npos);
    CHECK(c_code.find("R_ADDR") != std::string::npos);
    CHECK(c_code.find("R_CALL(to_runtime_printi)") != std::string::npos);
    CHECK(c_code.find("(sp - 8)") == std::string::npos);
    CHECK(c_code.find("R_MOV") != std::string::npos);
    CHECK(c_code.find("R_ADD") != std::string::npos);
    CHECK(c_code.find("R_SUB") != std::string::npos);
    CHECK(c_code.find("R_RET()") != std::string::npos);
    CHECK(c_code.find("TO_MAIN_WRAPPER(to_func_main)") != std::string::npos);

    std::cout << "[PASS] test_c_code_invariants" << std::endl;
}

// Сквозной тест компиляции и исполнения сгенерированного Си-кода
void test_end_to_end_execution() {
    auto parse_res = parse_file("examples/fibonacci.to");
    CHECK(parse_res.success && parse_res.root != nullptr);

    SemanticAnalyzer analyzer;
    bool sem_ok = analyzer.analyze(parse_res.root);
    CHECK(sem_ok);

    hir::HIRGenerator hir_gen;
    auto hir_unit = hir_gen.generate(parse_res.root);
    auto lir_unit = lir::LIRGenerator::generate(hir_unit);

    std::string c_code = CCodeGenerator::generate_c(lir_unit);

    std::ofstream out("generated_fib.c");
    out << c_code;
    out.close();

    // На Linux используем собранный chibicc для проверки компиляции без оптимизаций
    int compile_res = -1;

#ifndef _WIN32
    std::string chibicc_bin = "tools/chibicc/chibicc";
    std::ifstream chibicc_check(chibicc_bin);
    if (chibicc_check.good()) {
        std::cout << "[INFO] Compiling generated code with chibicc..." << std::endl;
        compile_res = std::system("./tools/chibicc/chibicc -Ibackend/runtime generated_fib.c backend/runtime/to_runtime.c -o test_fib_run");
    } else {
        std::cout << "[INFO] Compiling generated code with gcc..." << std::endl;
        compile_res = std::system("gcc -Ibackend/runtime generated_fib.c backend/runtime/to_runtime.c -o test_fib_run");
    }
#else
    std::cout << "[INFO] Compiling generated code with gcc (Windows)..." << std::endl;
    compile_res = std::system("gcc -Ibackend/runtime generated_fib.c backend/runtime/to_runtime.c -o test_fib_run.exe");
#endif
    CHECK(compile_res == 0);

    #ifdef _WIN32
    int run_res = std::system(".\\test_fib_run.exe > test_fib_out.txt");
    #else
    int run_res = std::system("./test_fib_run > test_fib_out.txt");
    #endif
    CHECK(run_res == 0);

    std::ifstream out_check("test_fib_out.txt");
    std::string out_content((std::istreambuf_iterator<char>(out_check)), std::istreambuf_iterator<char>());
    CHECK(out_content.find("1") != std::string::npos);
    CHECK(out_content.find("55") != std::string::npos);

    std::cout << "[PASS] test_end_to_end_execution" << std::endl;
}

int main() {
    std::cout << "Running Lab 06 Codegen & Runtime Tests..." << std::endl;
    test_runtime_macros();
    test_c_code_invariants();
    test_end_to_end_execution();
    std::cout << "All Lab 06 Codegen tests passed!" << std::endl;
    return 0;
}
