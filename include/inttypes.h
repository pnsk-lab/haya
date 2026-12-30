#ifndef __HAYA_INTTYPES_H
#define __HAYA_INTTYPES_H

#include <stdint.h>
#include <stddef.h>

typedef struct { intmax_t quot, rem; } imaxdiv_t;

intmax_t imaxabs(intmax_t);
imaxdiv_t imaxdiv(intmax_t, intmax_t);
intmax_t strtoimax(const char *, char **, int);
uintmax_t strtoumax(const char *, char **, int);
intmax_t wcstoimax(const wchar_t *, wchar_t **, int);
uintmax_t wcstoumax(const wchar_t *, wchar_t **, int);

/* Narrow integers are promoted in printf and passed by address in scanf. */

#ifdef __ILP32__
#define __HAYA_FMT64 "ll"
#define __HAYA_FMTPTR ""
#else
#define __HAYA_FMT64 "l"
#define __HAYA_FMTPTR "l"
#endif

#define PRId8 "d"
#define PRIi8 "i"
#define PRIo8 "o"
#define PRIu8 "u"
#define PRIx8 "x"
#define PRIX8 "X"
#define PRId16 "d"
#define PRIi16 "i"
#define PRIo16 "o"
#define PRIu16 "u"
#define PRIx16 "x"
#define PRIX16 "X"
#define PRId32 "d"
#define PRIi32 "i"
#define PRIo32 "o"
#define PRIu32 "u"
#define PRIx32 "x"
#define PRIX32 "X"
#define PRId64 __HAYA_FMT64 "d"
#define PRIi64 __HAYA_FMT64 "i"
#define PRIo64 __HAYA_FMT64 "o"
#define PRIu64 __HAYA_FMT64 "u"
#define PRIx64 __HAYA_FMT64 "x"
#define PRIX64 __HAYA_FMT64 "X"

#define PRIdLEAST8 "d"
#define PRIiLEAST8 "i"
#define PRIoLEAST8 "o"
#define PRIuLEAST8 "u"
#define PRIxLEAST8 "x"
#define PRIXLEAST8 "X"
#define PRIdLEAST16 "d"
#define PRIiLEAST16 "i"
#define PRIoLEAST16 "o"
#define PRIuLEAST16 "u"
#define PRIxLEAST16 "x"
#define PRIXLEAST16 "X"
#define PRIdLEAST32 "d"
#define PRIiLEAST32 "i"
#define PRIoLEAST32 "o"
#define PRIuLEAST32 "u"
#define PRIxLEAST32 "x"
#define PRIXLEAST32 "X"
#define PRIdLEAST64 PRId64
#define PRIiLEAST64 PRIi64
#define PRIoLEAST64 PRIo64
#define PRIuLEAST64 PRIu64
#define PRIxLEAST64 PRIx64
#define PRIXLEAST64 PRIX64

#define PRIdFAST8 "d"
#define PRIiFAST8 "i"
#define PRIoFAST8 "o"
#define PRIuFAST8 "u"
#define PRIxFAST8 "x"
#define PRIXFAST8 "X"
#define PRIdFAST16 PRIdPTR
#define PRIiFAST16 PRIiPTR
#define PRIoFAST16 PRIoPTR
#define PRIuFAST16 PRIuPTR
#define PRIxFAST16 PRIxPTR
#define PRIXFAST16 PRIXPTR
#define PRIdFAST32 PRIdPTR
#define PRIiFAST32 PRIiPTR
#define PRIoFAST32 PRIoPTR
#define PRIuFAST32 PRIuPTR
#define PRIxFAST32 PRIxPTR
#define PRIXFAST32 PRIXPTR
#define PRIdFAST64 PRId64
#define PRIiFAST64 PRIi64
#define PRIoFAST64 PRIo64
#define PRIuFAST64 PRIu64
#define PRIxFAST64 PRIx64
#define PRIXFAST64 PRIX64

#define PRIdMAX PRId64
#define PRIiMAX PRIi64
#define PRIoMAX PRIo64
#define PRIuMAX PRIu64
#define PRIxMAX PRIx64
#define PRIXMAX PRIX64
#define PRIdPTR __HAYA_FMTPTR "d"
#define PRIiPTR __HAYA_FMTPTR "i"
#define PRIoPTR __HAYA_FMTPTR "o"
#define PRIuPTR __HAYA_FMTPTR "u"
#define PRIxPTR __HAYA_FMTPTR "x"
#define PRIXPTR __HAYA_FMTPTR "X"

#define SCNd8 "hhd"
#define SCNi8 "hhi"
#define SCNo8 "hho"
#define SCNu8 "hhu"
#define SCNx8 "hhx"
#define SCNd16 "hd"
#define SCNi16 "hi"
#define SCNo16 "ho"
#define SCNu16 "hu"
#define SCNx16 "hx"
#define SCNd32 "d"
#define SCNi32 "i"
#define SCNo32 "o"
#define SCNu32 "u"
#define SCNx32 "x"
#define SCNd64 __HAYA_FMT64 "d"
#define SCNi64 __HAYA_FMT64 "i"
#define SCNo64 __HAYA_FMT64 "o"
#define SCNu64 __HAYA_FMT64 "u"
#define SCNx64 __HAYA_FMT64 "x"

#define SCNdLEAST8 "hhd"
#define SCNiLEAST8 "hhi"
#define SCNoLEAST8 "hho"
#define SCNuLEAST8 "hhu"
#define SCNxLEAST8 "hhx"
#define SCNdLEAST16 "hd"
#define SCNiLEAST16 "hi"
#define SCNoLEAST16 "ho"
#define SCNuLEAST16 "hu"
#define SCNxLEAST16 "hx"
#define SCNdLEAST32 "d"
#define SCNiLEAST32 "i"
#define SCNoLEAST32 "o"
#define SCNuLEAST32 "u"
#define SCNxLEAST32 "x"
#define SCNdLEAST64 SCNd64
#define SCNiLEAST64 SCNi64
#define SCNoLEAST64 SCNo64
#define SCNuLEAST64 SCNu64
#define SCNxLEAST64 SCNx64

#define SCNdFAST8 "hhd"
#define SCNiFAST8 "hhi"
#define SCNoFAST8 "hho"
#define SCNuFAST8 "hhu"
#define SCNxFAST8 "hhx"
#define SCNdFAST16 SCNdPTR
#define SCNiFAST16 SCNiPTR
#define SCNoFAST16 SCNoPTR
#define SCNuFAST16 SCNuPTR
#define SCNxFAST16 SCNxPTR
#define SCNdFAST32 SCNdPTR
#define SCNiFAST32 SCNiPTR
#define SCNoFAST32 SCNoPTR
#define SCNuFAST32 SCNuPTR
#define SCNxFAST32 SCNxPTR
#define SCNdFAST64 SCNd64
#define SCNiFAST64 SCNi64
#define SCNoFAST64 SCNo64
#define SCNuFAST64 SCNu64
#define SCNxFAST64 SCNx64

#define SCNdMAX SCNd64
#define SCNiMAX SCNi64
#define SCNoMAX SCNo64
#define SCNuMAX SCNu64
#define SCNxMAX SCNx64
#define SCNdPTR __HAYA_FMTPTR "d"
#define SCNiPTR __HAYA_FMTPTR "i"
#define SCNoPTR __HAYA_FMTPTR "o"
#define SCNuPTR __HAYA_FMTPTR "u"
#define SCNxPTR __HAYA_FMTPTR "x"

#endif
