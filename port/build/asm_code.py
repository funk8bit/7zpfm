#!/usr/bin/env python3
"""asm_code.py - the code of one routine from an ELF64 object that uasm
assembled from upstream's x86-64 assembly (port/CMakeLists.txt,
zpf_x64_asm_source).

The object must hold exactly one non-empty code section, no relocations and
the routine as a global symbol at the start of that section. Its bytes are
then position-independent: a macOS x86_64 slice embeds them unchanged
(System V ABI, as on Linux), and the x64_paths test finds them in its binary.

Usage: python3 port/build/asm_code.py <object> <symbol> <output>
"""
import struct
import sys

SHT_SYMTAB, SHT_RELA, SHT_REL = 2, 4, 9
SHF_EXECINSTR = 0x4
STB_GLOBAL = 1
MAX_ALIGN = 64  # the generated wrapper aligns the code to 64 bytes


def fail(message):
    sys.exit(f'asm_code: {message}')


def code(data, symbol):
    if data[:6] != b'\x7fELF\x02\x01':
        fail('not a little-endian ELF64 object')
    shoff, = struct.unpack_from('<Q', data, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 0x3a)
    headers = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * shentsize) for i in range(shnum)]
    names = headers[shstrndx]

    def string(table, offset):
        start = table[4] + offset
        return data[start:data.index(b'\0', start)].decode()

    if any(h[1] in (SHT_RELA, SHT_REL) and h[5] for h in headers):
        fail('relocations present')
    executable = [i for i, h in enumerate(headers) if h[2] & SHF_EXECINSTR and h[5]]
    if len(executable) != 1:
        fail(f'expected one code section, found {[string(names, headers[i][0]) for i in executable]}')
    index = executable[0]
    section = headers[index]
    if section[8] > MAX_ALIGN:
        fail(f'code alignment {section[8]} exceeds {MAX_ALIGN}')
    symtab = next((h for h in headers if h[1] == SHT_SYMTAB), None)
    if not symtab:
        fail('no symbol table')
    strtab = headers[symtab[6]]
    for offset in range(symtab[4], symtab[4] + symtab[5], 24):
        name, info, _, shndx, value, _ = struct.unpack_from('<IBBHQQ', data, offset)
        if string(strtab, name) == symbol:
            if info >> 4 != STB_GLOBAL or shndx != index or value:
                fail(f'{symbol} is not global at the start of the code section')
            return data[section[4]:section[4] + section[5]]
    fail(f'{symbol} not defined')


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    with open(sys.argv[1], 'rb') as source:
        data = source.read()
    with open(sys.argv[3], 'wb') as output:
        output.write(code(data, sys.argv[2]))


if __name__ == '__main__':
    main()
