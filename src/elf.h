#ifndef HAYA_ELF_H
#define HAYA_ELF_H

/* The on-disk ELF64 records used by the reader and linker. Haya targets
   little-endian x86-64, whose native layout matches the file encoding. */
#include <stdint.h>

typedef uint16_t Elf64_Half;
typedef uint32_t Elf64_Word;
typedef int32_t  Elf64_Sword;
typedef uint64_t Elf64_Xword;
typedef int64_t  Elf64_Sxword;
typedef uint64_t Elf64_Addr;
typedef uint64_t Elf64_Off;

#define ELFMAG "\177ELF"
#define SELFMAG 4
enum {
    EI_MAG0, EI_MAG1, EI_MAG2, EI_MAG3, EI_CLASS, EI_DATA, EI_VERSION,
    EI_OSABI, EI_ABIVERSION, EI_PAD, EI_NIDENT = 16,
    ELFMAG0 = 127, ELFMAG1 = 'E', ELFMAG2 = 'L', ELFMAG3 = 'F',
    ELFCLASS64 = 2, ELFDATA2LSB = 1, EV_CURRENT = 1,
    ELFOSABI_NONE = 0, ELFOSABI_SYSV = 0, ELFOSABI_LINUX = 3,
    ET_REL = 1, ET_EXEC = 2, ET_DYN = 3, EM_X86_64 = 62
};

typedef struct {
    unsigned char e_ident[EI_NIDENT];
    Elf64_Half e_type, e_machine;
    Elf64_Word e_version;
    Elf64_Addr e_entry;
    Elf64_Off e_phoff, e_shoff;
    Elf64_Word e_flags;
    Elf64_Half e_ehsize, e_phentsize, e_phnum;
    Elf64_Half e_shentsize, e_shnum, e_shstrndx;
} Elf64_Ehdr;

typedef struct {
    Elf64_Word p_type, p_flags;
    Elf64_Off p_offset;
    Elf64_Addr p_vaddr, p_paddr;
    Elf64_Xword p_filesz, p_memsz, p_align;
} Elf64_Phdr;

enum {
    PT_NULL = 0, PT_LOAD = 1, PT_DYNAMIC = 2, PT_INTERP = 3, PT_NOTE = 4,
    PT_PHDR = 6, PT_TLS = 7, PT_GNU_EH_FRAME = 0x6474e550,
    PT_GNU_STACK = 0x6474e551, PT_GNU_RELRO = 0x6474e552,
    PF_X = 1, PF_W = 2, PF_R = 4
};

typedef struct {
    Elf64_Word sh_name, sh_type;
    Elf64_Xword sh_flags;
    Elf64_Addr sh_addr;
    Elf64_Off sh_offset;
    Elf64_Xword sh_size;
    Elf64_Word sh_link, sh_info;
    Elf64_Xword sh_addralign, sh_entsize;
} Elf64_Shdr;

enum {
    SHT_NULL = 0, SHT_PROGBITS = 1, SHT_SYMTAB = 2, SHT_STRTAB = 3,
    SHT_RELA = 4, SHT_HASH = 5, SHT_DYNAMIC = 6, SHT_NOTE = 7,
    SHT_NOBITS = 8, SHT_REL = 9, SHT_DYNSYM = 11,
    SHT_INIT_ARRAY = 14, SHT_FINI_ARRAY = 15, SHT_PREINIT_ARRAY = 16,
    SHT_GROUP = 17, SHT_SYMTAB_SHNDX = 18,
    SHT_GNU_HASH = 0x6ffffff6, SHT_GNU_verdef = 0x6ffffffd,
    SHT_GNU_verneed = 0x6ffffffe, SHT_GNU_versym = 0x6fffffff,
    SHF_WRITE = 1, SHF_ALLOC = 2, SHF_EXECINSTR = 4,
    SHF_MERGE = 16, SHF_STRINGS = 32, SHF_INFO_LINK = 64,
    SHF_GROUP = 512, SHF_TLS = 1024, SHF_COMPRESSED = 2048,
    SHN_UNDEF = 0, SHN_LORESERVE = 0xff00, SHN_ABS = 0xfff1,
    SHN_COMMON = 0xfff2, SHN_XINDEX = 0xffff
};

typedef struct {
    Elf64_Word st_name;
    unsigned char st_info, st_other;
    Elf64_Half st_shndx;
    Elf64_Addr st_value;
    Elf64_Xword st_size;
} Elf64_Sym;

enum {
    STB_LOCAL = 0, STB_GLOBAL = 1, STB_WEAK = 2, STB_GNU_UNIQUE = 10,
    STT_NOTYPE = 0, STT_OBJECT = 1, STT_FUNC = 2, STT_SECTION = 3,
    STT_FILE = 4, STT_COMMON = 5, STT_TLS = 6, STT_GNU_IFUNC = 10,
    STV_DEFAULT = 0, STV_INTERNAL = 1, STV_HIDDEN = 2, STV_PROTECTED = 3
};
#define ELF64_ST_BIND(i) ((i) >> 4)
#define ELF64_ST_TYPE(i) ((i) & 15)
#define ELF64_ST_INFO(b,t) (((b) << 4) | ((t) & 15))
#define ELF64_ST_VISIBILITY(v) ((v) & 3)

typedef struct {
    Elf64_Addr r_offset;
    Elf64_Xword r_info;
    Elf64_Sxword r_addend;
} Elf64_Rela;

#define ELF64_R_SYM(r) ((Elf64_Word)((r) >> 32))
#define ELF64_R_TYPE(r) ((Elf64_Word)(r))
#define ELF64_R_INFO(s,t) (((Elf64_Xword)(s) << 32) | (Elf64_Word)(t))
enum {
    R_X86_64_NONE = 0, R_X86_64_64 = 1, R_X86_64_PC32 = 2,
    R_X86_64_GOT32 = 3, R_X86_64_PLT32 = 4, R_X86_64_COPY = 5,
    R_X86_64_GLOB_DAT = 6, R_X86_64_JUMP_SLOT = 7, R_X86_64_RELATIVE = 8,
    R_X86_64_GOTPCREL = 9, R_X86_64_32 = 10, R_X86_64_32S = 11,
    R_X86_64_TPOFF64 = 18, R_X86_64_GOTTPOFF = 22, R_X86_64_TPOFF32 = 23,
    R_X86_64_PC64 = 24, R_X86_64_GOTPCRELX = 41,
    R_X86_64_REX_GOTPCRELX = 42
};

typedef struct {
    Elf64_Sxword d_tag;
    union {
        Elf64_Xword d_val;
        Elf64_Addr d_ptr;
    } d_un;
} Elf64_Dyn;

enum {
    DT_NULL = 0, DT_NEEDED = 1, DT_PLTRELSZ = 2, DT_PLTGOT = 3,
    DT_HASH = 4, DT_STRTAB = 5, DT_SYMTAB = 6, DT_RELA = 7,
    DT_RELASZ = 8, DT_RELAENT = 9, DT_STRSZ = 10, DT_SYMENT = 11,
    DT_INIT = 12, DT_FINI = 13, DT_SONAME = 14, DT_RPATH = 15,
    DT_SYMBOLIC = 16, DT_REL = 17, DT_RELSZ = 18, DT_RELENT = 19,
    DT_PLTREL = 20, DT_DEBUG = 21, DT_TEXTREL = 22, DT_JMPREL = 23,
    DT_BIND_NOW = 24, DT_INIT_ARRAY = 25, DT_FINI_ARRAY = 26,
    DT_INIT_ARRAYSZ = 27, DT_FINI_ARRAYSZ = 28, DT_RUNPATH = 29,
    DT_FLAGS = 30, DT_GNU_HASH = 0x6ffffef5, DT_VERSYM = 0x6ffffff0,
    DT_RELACOUNT = 0x6ffffff9, DT_FLAGS_1 = 0x6ffffffb,
    DT_VERDEF = 0x6ffffffc, DT_VERDEFNUM = 0x6ffffffd,
    DT_VERNEED = 0x6ffffffe, DT_VERNEEDNUM = 0x6fffffff,
    DF_BIND_NOW = 8, DF_STATIC_TLS = 16, DF_1_NOW = 1, DF_1_PIE = 0x08000000
};

typedef Elf64_Half Elf64_Versym;

typedef struct {
    Elf64_Half vd_version, vd_flags, vd_ndx, vd_cnt;
    Elf64_Word vd_hash, vd_aux, vd_next;
} Elf64_Verdef;

typedef struct {
    Elf64_Word vda_name, vda_next;
} Elf64_Verdaux;

typedef struct {
    Elf64_Half vn_version, vn_cnt;
    Elf64_Word vn_file, vn_aux, vn_next;
} Elf64_Verneed;

typedef struct {
    Elf64_Word vna_hash;
    Elf64_Half vna_flags, vna_other;
    Elf64_Word vna_name, vna_next;
} Elf64_Vernaux;

enum {
    VER_DEF_CURRENT = 1, VER_NEED_CURRENT = 1,
    VER_FLG_BASE = 1, VER_FLG_WEAK = 2,
    VER_NDX_LOCAL = 0, VER_NDX_GLOBAL = 1
};

#endif
