/* No guard around it: a program may include this again after it has defined or undefined NDEBUG,
 * which takes the checks out. */
#undef assert

/* Ends the program with status 134 if the condition is 0, and says on the console where. */
#ifdef NDEBUG
#define assert(condition) ((void)0)
#else
#define assert(condition) \
    ((condition) ? (void)0 : __assert_fail(__FILE__, __ASSERT_TEXT(__LINE__), __func__, #condition))
#endif

#undef __ASSERT_TEXT
#undef __ASSERT_WORDS
#define __ASSERT_TEXT(number)  __ASSERT_WORDS(number)
#define __ASSERT_WORDS(number) #number

#undef static_assert
#define static_assert _Static_assert

_Noreturn void __assert_fail(const char *__file, const char *__line, const char *__function,
                             const char *__condition);
