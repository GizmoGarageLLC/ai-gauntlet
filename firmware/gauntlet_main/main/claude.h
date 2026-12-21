#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void claude_init(void);
void claude_reset(void);
int claude_turns(void);

// Ask Claude. `jpeg` may be NULL. Returns malloc'd reply text (caller frees) or NULL;
// on failure `err` (if non-NULL) receives a short static description.
char *claude_ask(const char *user_text, const uint8_t *jpeg, size_t jpeg_len, const char **err);
