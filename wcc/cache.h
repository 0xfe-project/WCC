#ifndef CACHE_H
#define CACHE_H

#include "wcc.h"

void cache_set_program_path(const char *path);

char *cache_read_pp(const char *path, const char *cmdline_defines);
bool cache_write_pp(const char *path, Token *tok, const char *cmdline_defines);

char *cache_read_pp_named(const char *name, const char *cmdline_defines);
bool cache_write_pp_named(const char *name, Token *tok,
                          const char *cmdline_defines);

void cache_verify(const char *name, Token *cached, char *path, char *text);

#endif
