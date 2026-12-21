#pragma once

// Keys are reported as characters: '0'-'9', '*', '#', and
#define KEY_CALL 'C'
#define KEY_END 'E'
#define KEY_UP 'U'
#define KEY_DOWN 'D'

typedef void (*key_cb_t)(char key);

// Starts the GPIO button scanner (if enabled) and the serial console key reader:
// on the console, digits * # as they are, Enter or c = Call, x or e = End, u / d = Up / Down.
void keypad_start(key_cb_t cb);
