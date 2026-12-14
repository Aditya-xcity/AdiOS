// In-place, bounded command-line tokenizer. Pure C++: no Arduino dependency,
// so it is unit-tested on the host (tests/host/test_utils.cpp).
#pragma once
#include <stdint.h>

enum { TOK_OK = 0, TOK_TOO_MANY = 1, TOK_UNTERMINATED = 2 };

// Splits `line` in place (writes NULs). Whitespace separates tokens; a token
// starting with '"' extends to the closing '"' (no escapes). argv[] holds at
// most max_argv pointers into `line`. Returns a TOK_* status; *argc is valid
// for the tokens found before an error.
int8_t tokenize_line(char* line, char** argv, uint8_t max_argv, uint8_t* argc);

// Strict unsigned decimal parse into uint16_t. Rejects empty, non-digits and
// values > 65535.
bool parse_u16(const char* s, uint16_t* out);
