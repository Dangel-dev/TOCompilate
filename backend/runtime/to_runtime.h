//
// Created by dangel on 22.11.2026.
//

#ifndef TO_RUNTIME_H
#define TO_RUNTIME_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>

#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>
#include <fcntl.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Регистровый файл виртуальной машины и указатели стека
extern uint64_t r[16];
extern uint64_t sp;
extern uint64_t bp;

// Макросы операций псевдоассемблера
#define R_MOV(dst, src)              ((dst) = (uint64_t)(src))
#define R_ADD(dst, a, b)             ((dst) = (uint64_t)(a) + (uint64_t)(b))
#define R_SUB(dst, a, b)             ((dst) = (uint64_t)(a) - (uint64_t)(b))
#define R_MUL(dst, a, b)             ((dst) = (uint64_t)(a) * (uint64_t)(b))
#define R_DIV(dst, a, b)             ((dst) = (uint64_t)((int64_t)(a) / (int64_t)(b)))
#define R_MOD(dst, a, b)             ((dst) = (uint64_t)((int64_t)(a) % (int64_t)(b)))
#define R_AND(dst, a, b)             ((dst) = (uint64_t)(a) & (uint64_t)(b))
#define R_OR(dst, a, b)              ((dst) = (uint64_t)(a) | (uint64_t)(b))
#define R_XOR(dst, a, b)             ((dst) = (uint64_t)(a) ^ (uint64_t)(b))
#define R_SHL(dst, a, b)             ((dst) = (uint64_t)(a) << (uint64_t)(b))
#define R_SHR(dst, a, b)             ((dst) = (uint64_t)(a) >> (uint64_t)(b))
#define R_NEG(dst, a)                ((dst) = 0ULL - (uint64_t)(a))
#define R_NOT(dst, a)                ((dst) = !(a))

#define R_CMP_EQ(dst, a, b)          ((dst) = ((uint64_t)(a) == (uint64_t)(b)))
#define R_CMP_NE(dst, a, b)          ((dst) = ((uint64_t)(a) != (uint64_t)(b)))
#define R_CMP_LT(dst, a, b)          ((dst) = ((int64_t)(a) < (int64_t)(b)))
#define R_CMP_LE(dst, a, b)          ((dst) = ((int64_t)(a) <= (int64_t)(b)))
#define R_CMP_GT(dst, a, b)          ((dst) = ((int64_t)(a) > (int64_t)(b)))
#define R_CMP_GE(dst, a, b)          ((dst) = ((int64_t)(a) >= (int64_t)(b)))

// Пустой оператор после метки для совместимости с C99 перед '}'
#define R_LABEL(lbl)                 lbl: ;
#define R_JMP(target)                goto target
#define R_JNZ(cond, target)          do { if (cond) goto target; } while(0)
#define R_JZ(cond, target)           do { if (!(cond)) goto target; } while(0)
#define R_BRANCH(cond, t_lbl, f_lbl) do { if (cond) goto t_lbl; else goto f_lbl; } while(0)

#define R_CALL(func)                 func()
#define R_CALL_PTR(ptr)              (((void(*)(void))(uintptr_t)(ptr))())
#define R_RET()                      return

// Работа с памятью и смещениями стекового кадра без голых +/- в теле функций
#define R_LOAD(dst, addr)            ((dst) = *(uint64_t*)(uintptr_t)(addr))
#define R_STORE(addr, src)           (*(uint64_t*)(uintptr_t)(addr) = (uint64_t)(src))
#define R_LOAD8(dst, addr)           ((dst) = *(uint8_t*)(uintptr_t)(addr))
#define R_STORE8(addr, src)          (*(uint8_t*)(uintptr_t)(addr) = (uint8_t)(src))
#define R_LOAD_OFF(dst, base, off)   ((dst) = *(uint64_t*)(uintptr_t)((uint64_t)(base) + (int64_t)(off)))
#define R_STORE_OFF(base, off, src)  (*(uint64_t*)(uintptr_t)((uint64_t)(base) + (int64_t)(off)) = (uint64_t)(src))
#define R_LEA_OFF(dst, base, off)    ((dst) = (uint64_t)((uint64_t)(base) + (int64_t)(off)))

// Взятие адреса функции или глобального объекта
#define R_ADDR(dst, sym)             ((dst) = (uint64_t)(uintptr_t)(&(sym)))

// Системные вызовы и libc обертки

uint64_t sys_open(const char* path, int flags, int mode);
int64_t  sys_read(uint64_t fd, void* buf, size_t count);
int64_t  sys_write(uint64_t fd, const void* buf, size_t count);
int32_t  sys_close(uint64_t fd);
uint64_t sys_malloc(size_t size);
void     sys_free(uint64_t ptr);

// Вспомогательный ввод-вывод
void to_runtime_printi(void);
void to_runtime_prints(void);

// Обертка над функцией main: argc, argv -> r[0], r[1]
#define TO_MAIN_WRAPPER(entry_func) \
int main(int argc, char** argv) { \
    r[0] = (uint64_t)argc; \
    r[1] = (uint64_t)(uintptr_t)argv; \
    entry_func(); \
    return (int)r[0]; \
}

#ifdef __cplusplus
}
#endif

#endif // TO_RUNTIME_H
