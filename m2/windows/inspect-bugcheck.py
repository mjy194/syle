"""Read a frozen four-core/4-GiB Syle Windows fault through QMP, without images."""
import argparse
import json
from pathlib import Path
import re
import socket
import struct
import subprocess
import tempfile

import pefile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('qmp', type=Path)
    parser.add_argument('elf', type=Path, help='matching Syle ELF with DWARF')
    parser.add_argument('nt_image', type=Path, help='matching Windows kernel PE')
    parser.add_argument('--stacks', action='store_true', help='search current kernel stacks for the saved fault context')
    parser.add_argument('--read', action='append', default=[], metavar='ADDRESS:SIZE',
                        help='read a bounded guest virtual-memory range')
    args = parser.parse_args()
    expressions = ('&mem.ram[0]', '&mode.cr3', '&state.guest.msr[1]')
    command = ['gdb', '-nx', '-q', '-batch', str(args.elf.resolve())]
    for expression in expressions:
        command += ['-ex', 'p/x ' + expression]
    result = subprocess.check_output(command, text=True)
    addresses = [int(value, 16) for value in re.findall(r'\$\d+ = (0x[0-9a-f]+)', result)]
    if len(addresses) != 3:
        raise ValueError('cannot resolve matching guest-memory layout from DWARF')
    ram, cr3_address, lstar_address = addresses
    pe = pefile.PE(str(args.nt_image))
    exports = {symbol.name.decode(): symbol.address for symbol in pe.DIRECTORY_ENTRY_EXPORT.symbols
               if symbol.name in (b'KiBugCheckData', b'PsLoadedModuleList', b'KeQueryPrcbAddress', b'MmGetVirtualForPhysical')}
    with tempfile.TemporaryDirectory(prefix='syle-bugcheck-') as temporary, \
            socket.socket(socket.AF_UNIX) as connection:
        connection.settimeout(10)
        connection.connect(str(args.qmp.resolve()))
        stream = connection.makefile('rwb', buffering=0)
        if 'QMP' not in json.loads(stream.readline()):
            raise ValueError('invalid QMP greeting')

        def qmp(name, **arguments):
            stream.write((json.dumps({'execute': name, 'arguments': arguments}) + '\n').encode())
            while True:
                reply = json.loads(stream.readline())
                if 'return' in reply:
                    return reply['return']
                if 'error' in reply:
                    raise ValueError(reply['error'])

        qmp('qmp_capabilities')
        pages = {}
        capture = Path(temporary) / 'page.bin'

        def physical(address, count):
            output = bytearray()
            while count:
                page = address & ~4095
                if page not in pages:
                    qmp('pmemsave', val=page, size=4096, filename=str(capture))
                    pages[page] = capture.read_bytes()
                    if len(pages[page]) != 4096:
                        raise ValueError('short physical-memory sample')
                take = min(count, 4096 - (address & 4095))
                output += pages[page][address & 4095:(address & 4095) + take]
                address += take
                count -= take
            return bytes(output)

        def host64(address):
            return int.from_bytes(physical(address, 8), 'little')

        def guest(address, count):
            output = bytearray()
            while count:
                if 0 <= address < 1 << 30:
                    index = address >> 12
                elif 4 << 30 <= address < 7 << 30:
                    index = (address - (3 << 30)) >> 12
                else:
                    raise ValueError(f'outside fixed guest RAM: {address:#x}')
                frame = host64(ram + 8 * index)
                if not frame or frame & 4095:
                    raise ValueError('guest page has no pinned backing')
                take = min(count, 4096 - (address & 4095))
                output += physical(frame + (address & 4095), take)
                count -= take
                address += take
            return bytes(output)

        cr3 = host64(cr3_address) & ~4095

        def virtual(address, count):
            output = bytearray()
            while count:
                table = cr3
                for shift in (39, 30, 21, 12):
                    entry = int.from_bytes(guest(table + 8 * ((address >> shift) & 511), 8), 'little')
                    if not entry & 1:
                        raise ValueError(f'unmapped virtual address: {address:#x}')
                    table = entry & 0x000ffffffffff000
                    if shift == 12 or shift in (30, 21) and entry & 128:
                        mask = (1 << shift) - 1
                        target = (table & ~mask) | (address & mask)
                        break
                take = min(count, 4096 - (address & 4095))
                output += guest(target, take)
                address += take
                count -= take
            return bytes(output)

        def integer(address, width=8):
            return int.from_bytes(virtual(address, width), 'little')

        lstar = host64(lstar_address)
        nt = lstar - 0xbb3200
        if virtual(nt, 2) != b'MZ':
            raise ValueError('kernel base mismatch; update LSTAR RVA for this kernel')
        header = nt + integer(nt + 0x3c, 4)
        if virtual(header, 4) != b'PE\0\0' or \
                integer(header + 8, 4) != pe.FILE_HEADER.TimeDateStamp or \
                integer(header + 24 + 56, 4) != pe.OPTIONAL_HEADER.SizeOfImage:
            raise ValueError('guest kernel differs from the supplied PE')
        data = [integer(nt + exports['KiBugCheckData'] + 8 * i) for i in range(5)]
        report = {'cr3': hex(cr3), 'kernel': hex(nt), 'bugcheck': [hex(value) for value in data]}
        if data[0] in (0x1e, 0x7e, 0x1000007e):
            pc = data[2]
            report['fault_bytes'] = virtual(pc, 16).hex(' ')
            head = nt + exports['PsLoadedModuleList']
            node = integer(head)
            visited = set()
            while node != head and node not in visited and len(visited) < 1024:
                visited.add(node)
                base, size = integer(node + 0x30), integer(node + 0x40, 4)
                if base <= pc < base + size:
                    length, pointer = integer(node + 0x58, 2), integer(node + 0x60)
                    report['module'] = virtual(pointer, min(length, 512)).decode('utf-16le')
                    report['module_offset'] = hex(pc - base)
                    break
                node = integer(node)
            context = data[4] if data[0] != 0x1e else 0
            if context and integer(context + 0xf8) == pc:
                report['context'] = {name: hex(integer(context + offset)) for name, offset in
                                     [('rax', 0x78), ('rcx', 0x80), ('rdx', 0x88), ('rsp', 0x98),
                                      ('rsi', 0xa8), ('rdi', 0xb0), ('rip', 0xf8)]}
            record = data[3] if data[0] != 0x1e else 0
            if record and integer(record, 4) == data[1] & 0xffffffff:
                report['exception_information'] = [hex(integer(record + 32 + 8 * i))
                                                   for i in range(min(integer(record + 24, 4), 3))]
            if data[0] == 0x1e:
                report['exception_information'] = [hex(value) for value in data[3:]]
            if args.stacks:
                rva = exports['KeQueryPrcbAddress']
                code = pe.get_data(rva, 16)
                if code[2:5] != b'\x48\x8d\x0d':
                    raise ValueError('unexpected KeQueryPrcbAddress layout')
                processor_block = nt + rva + 9 + struct.unpack_from('<i', code, 5)[0]
                report['stack_contexts'] = []
                for cpu in range(4):
                    prcb = integer(processor_block + 8 * cpu)
                    thread = integer(prcb + 8)
                    low, high = integer(thread + 0x30), integer(thread + 0x38)
                    if not 0 < high - low <= 1024 * 1024:
                        continue
                    for page in range(low & ~4095, high, 4096):
                        try:
                            raw = virtual(page, min(4096, high - page))
                        except ValueError:
                            continue
                        for offset in range(0, len(raw) - 7, 8):
                            if int.from_bytes(raw[offset:offset + 8], 'little') != pc:
                                continue
                            context = page + offset - 0xf8
                            try:
                                if not integer(context + 0x30, 4) & 0x100000 or integer(context + 0x38, 2) != 0x10:
                                    continue
                                registers = {name: hex(integer(context + position)) for name, position in
                                             [('rax', 0x78), ('rcx', 0x80), ('rdx', 0x88), ('rbx', 0x90),
                                              ('rsp', 0x98), ('rbp', 0xa0), ('rsi', 0xa8), ('rdi', 0xb0),
                                              ('r10', 0xc8), ('rip', 0xf8)]}
                                report['stack_contexts'].append({'cpu': cpu, 'thread': hex(thread),
                                                                 'context': hex(context), 'registers': registers})
                            except ValueError:
                                continue
            report['physical_to_virtual_code'] = virtual(nt + exports['MmGetVirtualForPhysical'], 64).hex(' ')
        if args.read:
            report['reads'] = {}
            for request in args.read:
                address, size = (int(value, 0) for value in request.split(':'))
                if not 0 < size <= 65536:
                    raise ValueError('read size must be 1..65536 bytes')
                report['reads'][request] = virtual(address, size).hex(' ')
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
