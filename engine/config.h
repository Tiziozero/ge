#pragma once
#include "modal.h"

// Evaluate a fresh Lua state. Commit only a fully evaluated configuration.
bool load_config(Keymap *out, const char *source, size_t length,
                 const char *base, char *message, size_t capacity);
