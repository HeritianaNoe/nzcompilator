#include "nz_runtime.h"
#include <setjmp.h>
#include <string.h>
#include <stdio.h>

static int expect_number_format(void) {
    jmp_buf* env = (jmp_buf*)nz_try_push();
    if (setjmp(*env) == 0) {
        (void)nz_parse_int_base("102", 2);
        nz_try_end();
        return 0;
    }
    const char* message = nz_caught_message();
    int ok = message && strstr(message, "NumberFormatException") != NULL;
    nz_try_end();
    return ok;
}

int main(void) {
    if (nz_parse_int("42") != 42) return 1;
    if (nz_parse_int_base("1010", 2) != 10) return 2;
    if (nz_parse_int_base("17", 8) != 15) return 3;
    if (nz_parse_int_base("42", 10) != 42) return 4;
    if (nz_parse_int_base("FF", 16) != 255) return 5;
    if (strcmp(nz_str_trim("  NZ compiler  "), "NZ compiler") != 0) return 6;
    if (!nz_str_is_empty(nz_str_trim(" \t\r\n"))) return 7;
    if (!expect_number_format()) return 8;
    puts("NZ runtime tests passed");
    return 0;
}
