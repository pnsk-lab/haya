#ifndef HAYA_ENDIAN_H
#define HAYA_ENDIAN_H

#include <stdint.h>
#include <byteswap.h>

#define __LITTLE_ENDIAN 1234
#define __BIG_ENDIAN 4321
#define __PDP_ENDIAN 3412
#define __BYTE_ORDER __LITTLE_ENDIAN
#define __FLOAT_WORD_ORDER __BYTE_ORDER
#define LITTLE_ENDIAN __LITTLE_ENDIAN
#define BIG_ENDIAN __BIG_ENDIAN
#define PDP_ENDIAN __PDP_ENDIAN
#define BYTE_ORDER __BYTE_ORDER
#define htole16(v) ((uint16_t)(v))
#define htole32(v) ((uint32_t)(v))
#define htole64(v) ((uint64_t)(v))
#define le16toh(v) ((uint16_t)(v))
#define le32toh(v) ((uint32_t)(v))
#define le64toh(v) ((uint64_t)(v))
#define htobe16(v) bswap_16(v)
#define htobe32(v) bswap_32(v)
#define htobe64(v) bswap_64(v)
#define be16toh(v) bswap_16(v)
#define be32toh(v) bswap_32(v)
#define be64toh(v) bswap_64(v)

#endif
