#pragma once
#include <prizma/types.h>

NORETURN void shell_run(void);
/* Runs the kernel self-tests; returns true if all passed. */
bool selftest_run(void);
