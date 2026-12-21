#pragma once
#include "../engine/editor.h"

// Completion at the cursor. Suggestions from language servers come first; after them, the words
// in open files that start with what is typed before the cursor.
typedef struct {
    char *label;   /* shown in the list */
    char *insert;  /* what replaces the text from start to the cursor; NULL means the label */
    char *filter;  /* what the typed text must begin; NULL means the label */
    char *detail;  /* from a language server: a type or signature; NULL for words */
    size_t start;  /* where the text it replaces starts */
    bool server;   /* from a language server, rather than a word in a file */
} Choice;

typedef struct {
    unsigned panel;  /* id of the pane it completes in; zero while closed */
    size_t start;    /* where the word being completed starts */
    Choice *items;
    int count, capacity, selected, top;
    bool waiting;    /* language servers were asked and have not all answered */
} Completion;

// The start of the word that ends at pos.
size_t completion_start(const Document *d, size_t pos);
// Start a list in a pane for the word from start to cursor in current, with the words in current
// and the other documents that begin it, nearest the cursor first. The list stays open with no
// items while language servers are still to answer.
void completion_open(Completion *c, unsigned panel, const Document *current, size_t start, size_t cursor,
                     const Document *const *others, int other_count);
// A language server's suggestion, with copies of the strings. False when out of memory.
bool completion_choice(Choice *out, const char *label, const char *insert, const char *filter,
                       const char *detail, size_t start);
// Whether a choice still fits what is typed between its start and the cursor.
bool completion_fits(const Choice *choice, const Document *d, size_t cursor);
// Put a server's suggestions, in their order, ahead of everything in the list, taking them
// over. Words that insert the same text as one of them are dropped, so nothing is listed twice.
bool completion_add(Completion *c, Choice *batch, int count);
void completion_free_choice(Choice *choice);
// Keep only what still fits after more was typed. False, with the list closed, if nothing does
// and no server is still to answer.
bool completion_narrow(Completion *c, const Document *d, size_t cursor);
// The text to insert for a choice.
const char *choice_text(const Choice *choice);
void completion_close(Completion *c);
