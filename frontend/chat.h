#pragma once
#include "../engine/editor.h"
#include <SDL3/SDL.h>
#include "cJSON.h"

typedef enum { CHAT_LOAD, CHAT_SEND, CHAT_CLEAR } ChatOperation;
typedef struct {
    bool open, focused, submit_after_load;
    Rect box;
    Editor draft;
    cJSON *messages;
    int scroll;
    char error[256];
    SDL_Thread *thread;
    SDL_AtomicInt done, stop;
    ChatOperation op;
    char *body, *response;
} Chat;

void chat_focus(Chat *c, const char *selection, size_t length);
void chat_key(Chat *c, SDL_KeyboardEvent k);
void chat_input(Chat *c, const char *text);
bool chat_poll(Chat *c);
void chat_destroy(Chat *c);
