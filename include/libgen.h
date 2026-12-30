#ifndef HAYA_LIBGEN_H
#define HAYA_LIBGEN_H

char *dirname(char *);
char *__xpg_basename(char *);
#define basename __xpg_basename

#endif
