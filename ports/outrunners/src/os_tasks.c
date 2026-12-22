/*
    os_tasks.c - the game's two tasks (runtime/include/host/tasks.h) as stacks inside one AmigaOS process.

    Only one runs at a time and they hand over explicitly, so a switch is: keep the registers a C function
    must preserve, change the stack pointer, take the other side's registers. The process's stack bounds
    (tc_SPLower, tc_SPUpper) follow, for the parts of the system that look at them.
*/
#include <exec/types.h>
#include <exec/tasks.h>
#include <proto/exec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host/tasks.h"
#include "os.h"

#define TASK_STACK_SIZE (256UL << 10)

struct host_task
{
    void *sp;                       /* while it is set aside */
    APTR lower, upper;
    void (*start)(void);
    struct host_task *next;
};

static struct host_task shell_task;     /* the stack main() was called on */
static struct host_task *current, *game_tasks;
static int (*stack_body)(void);
static int stack_rc;

/* d2-d7/a2-a6 and fp2-fp7 are the registers the 68k C ABI preserves */
void switch_stacks(void **keep, void *next);
__asm__(
    "   .text\n"
    "   .even\n"
    "   .globl _switch_stacks\n"
    "_switch_stacks:\n"
    "   move.l  4(sp),a0\n"
    "   move.l  8(sp),a1\n"
    "   movem.l d2-d7/a2-a6,-(sp)\n"
    "   fmovem.x fp2-fp7,-(sp)\n"
    "   move.l  sp,(a0)\n"
    "   move.l  a1,sp\n"
    "   fmovem.x (sp)+,fp2-fp7\n"
    "   movem.l (sp)+,d2-d7/a2-a6\n"
    "   rts\n");

#define SAVED_BYTES (6 * 12 + 11 * 4)

static void use_bounds(const struct host_task *task)
{
    struct Task *me = FindTask(NULL);

    me->tc_SPLower = task->lower;
    me->tc_SPUpper = task->upper;
}

static struct host_task *shell(void)
{
    if (!current)
    {
        struct Task *me = FindTask(NULL);

        shell_task.lower = me->tc_SPLower;
        shell_task.upper = me->tc_SPUpper;
        current = &shell_task;
    }
    return &shell_task;
}

/* exit() may be called on any of the stacks: the C library goes back to the Shell's */
static void restore_bounds(void)
{
    use_bounds(&shell_task);
}

static void first_run(void)
{
    Permit();                       /* host_task_switch's */
    current->start();
    fprintf(stderr, "A task came to its end\n");
    exit(20);
}

static struct host_task *make_task(void (*start)(void), ULONG size)
{
    struct host_task *task = calloc(1, sizeof(*task));
    UBYTE *stack = malloc(size);
    ULONG *top;

    if (!task || !stack)
    {
        fprintf(stderr, "No memory for a task's stack\n");
        exit(20);
    }
    task->start = start;
    task->lower = stack;
    task->upper = stack + size;
    top = (ULONG *)(((ULONG)stack + size - 16) & ~3UL);
    *--top = 0;
    *--top = (ULONG)first_run;      /* what switch_stacks returns into */
    top = (ULONG *)((UBYTE *)top - SAVED_BYTES);
    memset(top, 0, SAVED_BYTES);
    task->sp = top;
    return task;
}

/* The game asks for "the task the caller already is": the port's, which program_stop goes back to */
host_task *host_task_main(void)
{
    if (!current)
        shell();
    return current;
}

host_task *host_task_create(void (*start)(void))
{
    struct host_task *task = make_task(start, TASK_STACK_SIZE);

    task->next = game_tasks;
    game_tasks = task;
    return task;
}

void os_free_game_tasks(void)
{
    while (game_tasks)
    {
        struct host_task *task = game_tasks;

        game_tasks = task->next;
        free(task->lower);
        free(task);
    }
}

void host_task_switch(host_task *to)
{
    struct host_task *from = current;

    if (to == from)
        return;
    Forbid();
    current = to;
    use_bounds(to);
    switch_stacks(&from->sp, to->sp);
    Permit();                       /* back here: the side that switched to us did a Forbid() */
}

host_task *host_task_current(void)
{
    return current;
}

static void run_body(void)
{
    stack_rc = stack_body();
    host_task_switch(&shell_task);
}

int os_run_with_stack(int (*body)(void), uint32_t stack_size)
{
    shell();
    atexit(restore_bounds);
    stack_body = body;
    host_task_switch(make_task(run_body, stack_size));
    return stack_rc;
}
