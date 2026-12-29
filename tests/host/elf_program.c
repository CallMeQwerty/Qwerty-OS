/* A program for elf_test.c, which loads it into a model of the memory and never runs it. The test
 * finds `about` by its name and learns from it what has to be where. */

static const char constant[] = "a constant";
static int variable = 0x12345678;
static char zeros[10000];                       /* the file has nothing for these */

void _start(void);

struct {
    char name[16];
    void (*start)(void);
    const char *constant;
    int *variable;
    char *zeros, *end;
} about = { "about elf_test", _start, constant, &variable, zeros, zeros + sizeof(zeros) };

void _start(void)
{
    for (;;)
        zeros[about.name[0]] = constant[variable & 7];
}
