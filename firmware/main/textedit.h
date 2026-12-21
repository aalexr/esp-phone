#pragma once
// Text entry on the 12-key pad, the way old mobile phones did it ("multi-tap"): press 2 once
// for a, twice for b, three times for c, four times for 2. A pause of one second, or another
// key, moves on to the next character.
//   *      switches between abc, ABC and 123
//   #      symbols: . - _ @ : / + and more (also in 123, so IP addresses are easy)
//   1      . @ - _ 1        0   space 0 +
//   Left / Right   move the cursor; Right also ends the character being tapped, so the same
//                  letter can follow at once
//   End    deletes the character before the cursor; with no text left, it cancels
//   OK or Call   done

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TE_MAX 64

typedef enum { TE_ABC, TE_UPPER, TE_NUM } te_mode_t;

typedef struct {
    char buf[TE_MAX + 1];
    size_t max;        // longest text allowed
    size_t cur;        // cursor: characters are typed and deleted in front of it
    te_mode_t mode;
    bool digits_only;  // number field: only 0-9, no modes
    char last_key;     // key being tapped repeatedly, 0 = none
    int tap;
    int64_t last_ms;   // when the last character was typed, 0 after a delete
} textedit_t;

typedef enum { TE_EDITING, TE_DONE, TE_CANCEL } te_result_t;

void te_begin(textedit_t *t, const char *initial, size_t max, te_mode_t mode, bool digits_only);
te_result_t te_key(textedit_t *t, char key, int64_t now_ms);
const char *te_mode_name(const textedit_t *t);  // "abc", "ABC", "123"

// True for a second after a character was typed: a hidden field shows its last character
// that long, so multi-tap is usable for passwords.
bool te_just_typed(const textedit_t *t, int64_t now_ms);
