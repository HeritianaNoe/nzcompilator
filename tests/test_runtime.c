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

    // Python-style remove(value): remove only the first matching value.
    NzIntArray* nums = nz_int_array_new();
    nz_int_array_push(nums, 10);
    nz_int_array_push(nums, 20);
    nz_int_array_push(nums, 20);
    nz_int_array_remove_value(nums, 20);
    if (nz_int_array_length(nums) != 2 || nz_int_array_get(nums, 1) != 20) return 9;
    nz_int_array_free(nums);

    NzStrArray* words = nz_str_array_new();
    nz_str_array_push(words, "NZ");
    nz_str_array_push(words, "Python");
    nz_str_array_push(words, "Python");
    nz_str_array_remove_value(words, "Python");
    if (nz_str_array_length(words) != 2 || strcmp(nz_str_array_get(words, 1), "Python") != 0) return 10;
    nz_release((NzObject*)words);

    puts("NZ runtime tests passed");
    return 0;
}
