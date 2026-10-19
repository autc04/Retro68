/*
 * Type-file fixture for DeRez Step 1.
 *
 * This file is valid only when the preprocessor is in DeRez mode. Both the
 * canonical and lower-case spellings must be defined.
 */

#if !DeRez
#error DeRez mode is not active (DeRez)
#endif

#if !derez
#error DeRez mode is not active (derez)
#endif

#if Rez
#error Rez mode is active in DeRez
#endif

#if rez
#error rez mode is active in DeRez
#endif

#if !defined(STEP1_DEFINE)
#error STEP1_DEFINE is not defined
#endif

#include "DeRezStep1Include.r"

type 'TEST' {
    integer;
};

/*
 * In types-only mode this statement must be ignored. 'MISS' has no type
 * definition, so compiling it would produce an error.
 */
resource 'MISS' (1) {
    1
};
