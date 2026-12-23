#pragma once
#include "modal.h"
#include "lua.h"

// Evaluate a fresh Lua state. Commit only a fully evaluated configuration.
// api, when given, adds functions to the ge table before init.lua runs.
// On success the Keymap keeps the state (map->lua); free_config closes it.
bool load_config(Keymap *out, const char *source, size_t length,
                 const char *base, char *message, size_t capacity,
                 void (*api)(lua_State *L, void *user), void *user);
// Attach the committed map after it has reached its permanent address.
typedef const char *(*ApplySetting)(void *user, const char *name);
void activate_settings(Keymap *map, ApplySetting apply, void *user);
void free_config(Keymap *map);
// The same language servers, in the same order, with the same commands and languages.
bool same_servers(const Keymap *a,const Keymap *b);
// The command an action name stands for, or NONE.
// Convert modifier prefixes in each chord, leaving literal keys case-sensitive.
void key_modifiers(char *key, bool legacy);
const char *command_name(Command cmd);
Command command_named(const char *name);
