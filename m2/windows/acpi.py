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
    # Independent top-level AML devices allow a runtime prefix with exactly one
    # ACPI0007 namespace object per enabled MADT processor, including the BSP.
    cpu_prefix = output / 'windows-cpus'
    source = cpu_prefix.with_suffix('.asl')
    devices = [f'Device (\\_SB.C{i:03X}) {{ Name (_HID, "ACPI0007") Name (_UID, 0x{i:02X}) }}'
               for i in range(128)]
    source.write_text('DefinitionBlock ("", "SSDT", 2, "SYLE", "VCPUS", 1) {\n'
                      + '\n'.join(devices) + '\n}\n')
    subprocess.run(['iasl', '-oa', '-p', str(cpu_prefix), str(source)], check=True)
    ssdt = cpu_prefix.with_suffix('.aml').read_bytes()
    stride, remainder = divmod(len(ssdt) - 36, len(devices))
    if remainder or not all(ssdt[36+i*stride:38+i*stride] == b'\x5b\x82'
                            for i in range(len(devices))):
        raise ValueError('processor SSDT device boundaries')
    # Pointer slots are consumed by OVMF's table loader. Keep FACS 64-byte aligned.
    tables = bytearray(64)
    facs_offset = len(tables)
    tables.extend(struct.pack('<4sI', b'FACS', 64).ljust(64, b'\0'))
    dsdt_offset = len(tables)
    tables.extend(dsdt)
    hpet_offset = len(tables)
    hpet = header(b'HPET', 56, 1)
    struct.pack_into('<I', hpet, 36, 0x80860201)
    struct.pack_into('<Q', hpet, 44, 0xfed00000)
    struct.pack_into('<H', hpet, 53, 128)
    hpet[9] = -sum(hpet) & 255
    tables.extend(hpet)

    fadt_offset = len(tables)
    fadt = header(b'FACP', 244, 3)
    struct.pack_into('<II', fadt, 36, facs_offset, dsdt_offset)
    struct.pack_into('<H', fadt, 46, 9)  # SCI
    for offset, port in ((56, 0xb000), (64, 0xb004), (76, 0xb008)):
        struct.pack_into('<I', fadt, offset, port)
    fadt[88:92] = bytes((4, 2, 0, 4))
    struct.pack_into('<HH', fadt, 96, 0xffff, 0xffff)  # no C2/C3
    struct.pack_into('<H', fadt, 109, 3)  # legacy devices and i8042 controller
    struct.pack_into('<I', fadt, 112, 1 << 10)  # RESET_REG_SUP
    struct.pack_into('<BBBBQB', fadt, 116, 1, 8, 0, 1, 0xcf9, 6)
    tables.extend(fadt)
    madt_offset = len(tables)
    madt = header(b'APIC', 56, 1)
    struct.pack_into('<II', madt, 36, 0xfee00000, 1)
    struct.pack_into('<BBBBII', madt, 44, 1, 12, cpus, 0, 0xfec00000, 0)
    tables.extend(madt)
    struct.pack_into('<III', tables, 0, fadt_offset, madt_offset, hpet_offset)

    name = b'etc/acpi/tables'.ljust(56, b'\0')
    def command(kind, payload):
        return (struct.pack('<I', kind) + payload).ljust(128, b'\0')
    loader = bytearray(command(1, name + struct.pack('<IB', 64, 1)))
    for offset in (0, 4, 8, 12, fadt_offset + 36, fadt_offset + 40):
        loader.extend(command(2, name + name + struct.pack('<IB', offset, 4)))
    loader.extend(command(3, name + struct.pack('<III', fadt_offset + 9, fadt_offset, len(fadt))))

    directory = bytearray(struct.pack('>I', 3))
    for size, key, filename in ((28, 0x20, b'etc/ramfb'), (len(tables), 0x21, name),
                                (len(loader), 0x22, b'etc/table-loader')):
        directory.extend(struct.pack('>IHH56s', size, key, 0, filename))
    with (kernel / 'firmware_windows_acpi.inc').open('w') as out:
        out.write(f'#define WIN_MADT_OFFSET {madt_offset}u\n')
        out.write(f'#define WIN_CPU_AML_BYTES {stride}u\n')
        for symbol, data in (('directory', directory), ('tables', tables), ('loader', loader), ('ssdt', ssdt)):
            out.write(f'static const uint8_t win_{symbol}[]={{\n')
            for i in range(0, len(data), 16):
                out.write(' ' + ','.join(f'0x{v:02x}' for v in data[i:i+16]) + ',\n')
            out.write('};\n')
