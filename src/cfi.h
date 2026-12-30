#ifndef HAYA_CFI_H
#define HAYA_CFI_H

#include "object.h"

/* Emit GNU CFI at native instruction boundaries. Offsets are relative
   to the unassembled function, before GAS chooses branch encodings. */
typedef struct Cfi Cfi;
Cfi *cfi_begin(Buf *out, const unsigned char *code, size_t size, Symbol *fn);
void cfi_step(Cfi *cfi, size_t offset);
void cfi_end(Cfi *cfi);
#endif
