#pragma once
#include <SDL3/SDL.h>
typedef struct Pty Pty;
Pty *pty_open(int cols,int rows,const char *dir);
void pty_close(Pty *p);
void pty_resize(Pty *p,int cols,int rows);
size_t pty_send(Pty *p,const char *data,size_t length);
int pty_receive(Pty *p,char *data,int capacity);
