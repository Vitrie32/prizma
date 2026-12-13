#pragma once
#include <stddef.h>

/* The user stack is 256 KiB. Programs that need deep recursion (the JavaScript engine) run their
 * main work on a larger block from malloc: call_on_stack(block, size, fn, arg) calls fn(arg) with
 * the stack pointer at the top of that block and returns fn's result. */
void *call_on_stack(void *stack, size_t size, void *(*fn)(void *), void *arg);
