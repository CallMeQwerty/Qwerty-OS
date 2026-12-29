#include <string.h>

#include <qwerty/sys.h>

static void print(const char *s)
{
    sys_write(SYS_HANDLE_OUT, s, strlen(s));
}

int main(int argc, char **argv)
{
    print("Hello from a program!\n");
    for (int i = 1; i < argc; i++) {
        print(argv[i]);
        print("\n");
    }
    return 0;
}
