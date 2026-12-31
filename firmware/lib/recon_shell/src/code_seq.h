#pragma once
/**
 * code_seq.h - the CODE pad's key presses (SETTINGS > CODE, app_offensive.cpp), in order: each
 * press is the code's next key or it is not. The pad shows which (the key lights red when it
 * was), so a wrong press starts the code again from its first key, itself not counted: what lit
 * red is exactly what counts, and a slip is put right by entering the code again from its start.
 *
 * Plain C, no allocation (host-tested: test/host/code_seq_test.cpp).
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mortal Kombat's blood code on the Mega Drive / Genesis, entered at its code screen. */
#define CODE_BLOOD "ABACABB"

typedef struct {
    uint8_t n;                          /* the code's keys pressed in order so far */
} code_seq_t;

typedef enum {
    CODE_SEQ_WRONG,                     /* not the next key: the code starts again (lights nothing) */
    CODE_SEQ_RIGHT,                     /* the code's next key (lights red) */
    CODE_SEQ_DONE,                      /* its last key: the whole code, in order; it starts again */
} code_seq_res_t;

void code_seq_reset(code_seq_t *s);

/* One press, its key's letter. A code that is empty, NULL or longer than 255 keys never
 * matches: every press is WRONG. */
code_seq_res_t code_seq_press(code_seq_t *s, char key, const char *code);

#ifdef __cplusplus
}
#endif
