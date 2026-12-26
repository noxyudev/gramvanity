// EN: selftest.h - startup crypto/address/GPU self-test and the deterministic-search unit tests.
// RU: selftest.h - стартовый self-test криптографии/адресов/GPU и unit-тесты детерминированного поиска.
#ifndef SV_SELFTEST_H
#define SV_SELFTEST_H

#include "backend.h"

// EN: Checks CPU primitives, address constructions and the compute backend against published vectors.
// EN: Dies with "SELF-TEST FAILED" on the first mismatch; gates every run.
// RU: Проверяет примитивы CPU, построение адресов и вычислительный бэкенд против опубликованных
// RU: векторов. При первом расхождении завершается с "SELF-TEST FAILED"; это условие любого запуска.
// EN: Same checks as self_test(), but returns -1 with a diagnostic in err instead of aborting.
// EN: Used by --backend auto fallback so a failing primary backend can safely try the next one.
// RU: Те же проверки, что и self_test(), но возвращает -1 с диагностикой в err вместо завершения.
// RU: Используется фоллбэком --backend auto для безопасной попытки следующего бэкенда.
int self_test_try(const ComputeBackend *be, ComputeContext *ctx, char *err, size_t err_cap);

void self_test(const ComputeBackend *be, ComputeContext *ctx);

// EN: Runs the deterministic-search unit tests and returns the process exit code (0 = all passed).
// RU: Запускает unit-тесты детерминированного поиска и возвращает код завершения (0 = всё прошло).
int selftest_det(void);

#endif
