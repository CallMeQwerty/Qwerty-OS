#include <stdlib.h>

#include "internal.h"

int main(int argc, char **argv, char **env);

/* stack points at argc, see crt0.asm. */
_Noreturn void __start(char **stack)
{
    int argc = *(int *)stack;
    char **argv = stack + 1;
    __environ = argv + argc + 1;
    exit(main(argc, argv, __environ));
}
