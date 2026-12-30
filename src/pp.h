#ifndef HAYA_PP_H
#define HAYA_PP_H

#include "base.h"

/* Evaluate expanded #if / #elif tokens; unresolved identifiers are zero. */
bool pp_if(Token *tokens, int count);

#endif
