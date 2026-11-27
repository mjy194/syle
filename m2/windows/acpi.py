"""Build the Windows fw_cfg table set for the legacy PCI guest."""
from pathlib import Path
import struct
import subprocess


def header(signature, length, revision):
    data = struct.pack('<4sIBB6s8sI4sI', signature, length, revision, 0,
                       b'SYLE  ', b'WINGUEST', 1, b'SYLE', 1)
    return bytearray(data.ljust(length, b'\0'))


def build(output, kernel, cpus=1):
    prefix = output / 'windows-dsdt'
    subprocess.run(['iasl', '-p', str(prefix), str(Path(__file__).with_name('pci.asl'))], check=True)
    dsdt = prefix.with_suffix('.aml').read_bytes()
    # Pointer slots are consumed by OVMF's table loader. Keep FACS 64-byte aligned.
    tables = bytearray(64)
    facs_offset = len(tables)
    tables.extend(struct.pack('<4sI', b'FACS', 64).ljust(64, b'\0'))
    dsdt_offset = len(tables)
    tables.extend(dsdt)
    madt_offset = len(tables)
    madt = header(b'APIC', 44 + cpus*8 + 12, 1)
    struct.pack_into('<II', madt, 36, 0xfee00000, 1)
    for cpu in range(cpus):
        struct.pack_into('<BBBBI', madt, 44 + 8*cpu, 0, 8, cpu, cpu, 1)
    struct.pack_into('<BBBBII', madt, 44 + 8*cpus, 1, 12, cpus, 0, 0xfec00000, 0)
    madt[9] = -sum(madt) & 255
    tables.extend(madt)

    hpet_offset = len(tables)
    hpet = header(b'HPET', 56, 1)
    struct.pack_into('<I', hpet, 36, 0x80860201)
    struct.pack_into('<Q', hpet, 44, 0xfed00000)
    struct.pack_into('<H', hpet, 53, 128)
    hpet[9] = -sum(hpet) & 255
    tables.extend(hpet)

    fadt_offset = len(tables)
    fadt = header(b'FACP', 116, 1)
    struct.pack_into('<II', fadt, 36, facs_offset, dsdt_offset)
    struct.pack_into('<H', fadt, 46, 9)  # SCI
    for offset, port in ((56, 0xb000), (64, 0xb004), (76, 0xb008)):
        struct.pack_into('<I', fadt, offset, port)
    fadt[88:92] = bytes((4, 2, 0, 4))
    struct.pack_into('<HH', fadt, 96, 0xffff, 0xffff)  # no C2/C3
    tables.extend(fadt)
    struct.pack_into('<III', tables, 0, fadt_offset, madt_offset, hpet_offset)

    name = b'etc/acpi/tables'.ljust(56, b'\0')
    def command(kind, payload):
        return (struct.pack('<I', kind) + payload).ljust(128, b'\0')
    loader = bytearray(command(1, name + struct.pack('<IB', 64, 1)))
    for offset in (0, 4, 8, fadt_offset + 36, fadt_offset + 40):
        loader.extend(command(2, name + name + struct.pack('<IB', offset, 4)))
    loader.extend(command(3, name + struct.pack('<III', fadt_offset + 9, fadt_offset, len(fadt))))

    directory = bytearray(struct.pack('>I', 3))
    for size, key, filename in ((28, 0x20, b'etc/ramfb'), (len(tables), 0x21, name),
                                (len(loader), 0x22, b'etc/table-loader')):
        directory.extend(struct.pack('>IHH56s', size, key, 0, filename))
    with (kernel / 'firmware_windows_acpi.inc').open('w') as out:
        for symbol, data in (('directory', directory), ('tables', tables), ('loader', loader)):
            out.write(f'static const uint8_t win_{symbol}[]={{\n')
            for i in range(0, len(data), 16):
                out.write(' ' + ','.join(f'0x{v:02x}' for v in data[i:i+16]) + ',\n')
            out.write('};\n')
