#pragma once
#include "../engine/modal.h"
#include "cJSON.h"

// The displayed transcript uses UTF-8 byte offsets, including for selections.
// Soft wraps are kept outside the text so they never appear in copied code.
typedef struct {
    unsigned origin, revision;
    ChatSettings settings;
    unsigned char *style;
    size_t *starts;
    int cols, tab_width, rows, first, visible;
    bool browsing;
    Modal modal;
} Transcript;

bool transcript_update(Transcript *t,Editor *e,const cJSON *messages,
                       const ChatSettings *settings,unsigned revision);
bool transcript_wrap(Transcript *t,const Document *d,int cols,int tab_width);
int transcript_row(const Transcript *t,size_t pos);
void transcript_move(Transcript *t,Editor *e,Command cmd);
void transcript_free(Transcript *t);
