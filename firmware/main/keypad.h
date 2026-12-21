#pragma once

// Keys are reported as characters: '0'-'9', '*', '#', and
#define KEY_CALL 'C'
#define KEY_END 'E'
#define KEY_UP 'U'
#define KEY_DOWN 'D'
#define KEY_LEFT 'L'
#define KEY_RIGHT 'R'
#define KEY_OK 'O'

typedef void (*key_cb_t)(char key);

// Starts the GPIO button scanner (if enabled) and the serial console key reader:
// on the console, digits * # as they are, Enter or c = Call, x or e = End, the arrow keys or
// u / d / l / r = Up / Down / Left / Right, o or Space = OK.
void keypad_start(key_cb_t cb);
