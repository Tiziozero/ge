#pragma once
#include "modal.h"
#include "lua.h"

// Evaluate a fresh Lua state. Commit only a fully evaluated configuration.
// api, when given, adds functions to the ge table before init.lua runs.
// On success the Keymap keeps the state (map->lua); free_config closes it.
bool load_config(Keymap *out, const char *source, size_t length,
                 const char *base, char *message, size_t capacity,
                 void (*api)(lua_State *L, void *user), void *user);
void free_config(Keymap *map);
// The command an action name stands for, or NONE.
Command command_named(const char *name);
