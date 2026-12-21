/**
 *    Name:        tasks.c
 *    Description: native stacks for the game's tasks (host/tasks.h): fibers on Windows, a switch of the stack
 *                 of its own on Android (whose C library has no ucontext routines), ucontext elsewhere
 *    Version:     0.1.0
 *    Created:     20-10-2026
 *    Modified:    27-10-2026
 *    Author:      Sebastian Toyos
 *
 *    license:BSD-3-Clause
 */
#if defined(__APPLE__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 600    /* (macOS keeps the ucontext routines behind it, and marks them deprecated) */
#endif
#include "host/tasks.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the C of a task nests as deep as the game's calls do, with the locals of the generated code */
#define TASK_STACK_SIZE (16u << 20)

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct host_task
{
	void *fiber;
	void (*start)(void);
};

static host_task main_task;
static host_task *current;

host_task *host_task_main(void)
{
	if (!main_task.fiber)
		main_task.fiber = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(NULL);
	if (!main_task.fiber)
	{
		fprintf(stderr, "The main task could not be set up\n");
		exit(3);
	}
	if (!current)
		current = &main_task;
	return &main_task;
}

static VOID CALLBACK run_task(LPVOID parameter)
{
	((host_task *)parameter)->start();
	fprintf(stderr, "A task came to its end\n");
	exit(3);
}

host_task *host_task_create(void (*start)(void))
{
	host_task *task = calloc(1, sizeof(*task));

	if (task)
	{
		task->start = start;
		task->fiber = CreateFiberEx(64u << 10, TASK_STACK_SIZE, 0, run_task, task);
	}
	if (!task || !task->fiber)
	{
		fprintf(stderr, "A task could not be created\n");
		exit(3);
	}
	return task;
}

void host_task_switch(host_task *to)
{
	if (to == current)
		return;
	current = to;
	SwitchToFiber(to->fiber);
}

#elif defined(__ANDROID__) && (defined(__arm__) || defined(__aarch64__))

/* Android's C library (bionic) has ucontext_t but none of getcontext, makecontext and swapcontext: a task is its
   stack pointer, and a switch pushes the registers the procedure call standard keeps across a call (AAPCS: r4-r11
   and d8-d15; AAPCS64: x19-x30 and d8-d15) on the stack it leaves and pops them from the one it goes to. A task
   not yet run has those registers laid out on its new stack so that the pop "returns" into run_task */

struct host_task
{
	void *sp;
	void *stack;
	void (*start)(void);
};

static host_task main_task;
static host_task *current;

/* saves the running task's registers on its stack and its stack pointer at *from, then takes up 'to' */
void host_task_swap_stacks(void **from, void *to);

#if defined(__arm__)
__asm__(
	".text\n"
	".align 2\n"
	".arm\n"
	".global host_task_swap_stacks\n"
	".hidden host_task_swap_stacks\n"
	".type host_task_swap_stacks, %function\n"
	"host_task_swap_stacks:\n"
	"	push {r4-r12, lr}\n"           /* (ten words: the stack stays 8-byte aligned) */
	"	vpush {d8-d15}\n"
	"	str sp, [r0]\n"
	"	mov sp, r1\n"
	"	vpop {d8-d15}\n"
	"	pop {r4-r12, pc}\n"            /* (pc's low bit picks Thumb or ARM, as bx does) */
	".size host_task_swap_stacks, .-host_task_swap_stacks\n");
#define SAVED_WORDS (16 + 10)          /* d8-d15 (two words each), r4-r12, lr */
#else
__asm__(
	".text\n"
	".align 2\n"
	".global host_task_swap_stacks\n"
	".hidden host_task_swap_stacks\n"
	".type host_task_swap_stacks, %function\n"
	"host_task_swap_stacks:\n"
	"	sub sp, sp, #160\n"
	"	stp x19, x20, [sp, #0]\n"
	"	stp x21, x22, [sp, #16]\n"
	"	stp x23, x24, [sp, #32]\n"
	"	stp x25, x26, [sp, #48]\n"
	"	stp x27, x28, [sp, #64]\n"
	"	stp x29, x30, [sp, #80]\n"
	"	stp d8, d9, [sp, #96]\n"
	"	stp d10, d11, [sp, #112]\n"
	"	stp d12, d13, [sp, #128]\n"
	"	stp d14, d15, [sp, #144]\n"
	"	mov x9, sp\n"
	"	str x9, [x0]\n"
	"	mov sp, x1\n"
	"	ldp x19, x20, [sp, #0]\n"
	"	ldp x21, x22, [sp, #16]\n"
	"	ldp x23, x24, [sp, #32]\n"
	"	ldp x25, x26, [sp, #48]\n"
	"	ldp x27, x28, [sp, #64]\n"
	"	ldp x29, x30, [sp, #80]\n"
	"	ldp d8, d9, [sp, #96]\n"
	"	ldp d10, d11, [sp, #112]\n"
	"	ldp d12, d13, [sp, #128]\n"
	"	ldp d14, d15, [sp, #144]\n"
	"	add sp, sp, #160\n"
	"	ret\n"
	".size host_task_swap_stacks, .-host_task_swap_stacks\n");
#define SAVED_WORDS 20                 /* x19-x30, d8-d15 */
#endif

host_task *host_task_main(void)
{
	if (!current)
		current = &main_task;
	return &main_task;
}

static void run_task(void)
{
	current->start();
	fprintf(stderr, "A task came to its end\n");
	exit(3);
}

host_task *host_task_create(void (*start)(void))
{
	host_task *task = calloc(1, sizeof(*task));
	uintptr_t *frame;

	if (task)
		task->stack = malloc(TASK_STACK_SIZE);
	if (!task || !task->stack)
	{
		fprintf(stderr, "A task could not be created\n");
		exit(3);
	}
	task->start = start;
	/* the registers the first switch pops, at the 16-byte aligned top of the stack; all 0 but the return
	   address (lr / x30), which is run_task */
	frame = (uintptr_t *)(((uintptr_t)task->stack + TASK_STACK_SIZE) & ~(uintptr_t)15) - SAVED_WORDS;
	memset(frame, 0, SAVED_WORDS * sizeof(uintptr_t));
#if defined(__arm__)
	frame[SAVED_WORDS - 1] = (uintptr_t)run_task;    /* (pc) */
#else
	frame[11] = (uintptr_t)run_task;                 /* (x30) */
#endif
	task->sp = frame;
	return task;
}

void host_task_switch(host_task *to)
{
	host_task *from = current;

	if (to == from)
		return;
	current = to;
	host_task_swap_stacks(&from->sp, to->sp);
}

#else

#include <ucontext.h>

#ifdef __APPLE__
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif

struct host_task
{
	ucontext_t context;
	void *stack;
	void (*start)(void);
};

static host_task main_task;
static host_task *current;

host_task *host_task_main(void)
{
	if (!current)
		current = &main_task;
	return &main_task;
}

static void run_task(void)
{
	current->start();
	fprintf(stderr, "A task came to its end\n");
	exit(3);
}

host_task *host_task_create(void (*start)(void))
{
	host_task *task = calloc(1, sizeof(*task));

	if (task)
		task->stack = malloc(TASK_STACK_SIZE);
	if (!task || !task->stack || getcontext(&task->context) != 0)
	{
		fprintf(stderr, "A task could not be created\n");
		exit(3);
	}
	task->start = start;
	task->context.uc_stack.ss_sp = task->stack;
	task->context.uc_stack.ss_size = TASK_STACK_SIZE;
	task->context.uc_link = NULL;
	makecontext(&task->context, run_task, 0);
	return task;
}

void host_task_switch(host_task *to)
{
	host_task *from = current;

	if (to == from)
		return;
	current = to;
	swapcontext(&from->context, &to->context);
}

#endif

host_task *host_task_current(void)
{
	return current;
}
