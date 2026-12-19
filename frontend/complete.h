#pragma once
#include "../engine/editor.h"

// Word completion: the words in open files that start with what is typed before the cursor.
typedef struct {
    unsigned panel;  /* id of the pane it completes in; zero while closed */
    size_t start;    /* where the word being completed starts */
    char **words;    /* nearest to the cursor first; all point into one block */
    char *block;
    int count, selected, top;
} Completion;

// The start of the word that ends at pos.
size_t completion_start(const Document *d, size_t pos);
// Fill the list for the word from start to cursor in current, looking in the other documents too.
// False, with the list closed, when no word fits.
bool completion_open(Completion *c, unsigned panel, const Document *current, size_t start, size_t cursor,
                     const Document *const *others, int other_count);
// Keep only the words that still fit after more was typed. False, with the list closed, if none do.
bool completion_narrow(Completion *c, const Document *d, size_t cursor);
void completion_close(Completion *c);
