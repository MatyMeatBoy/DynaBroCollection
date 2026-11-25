/* Linked into DYNA_PGO=GENERATE builds only: the Android ARM profile runtime on glibc. */
#include <stdio.h>
extern int *__errno_location(void);
int *__errno(void) { return __errno_location(); }
/* bionic's __sF[3] array is only used to address stderr in runtime warnings */
char __sF[3 * 256];
