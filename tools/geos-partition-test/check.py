"""Exercise the compiled serial routine in py65; no GEOS ROM required.

Run build.py first, then this file with py65 installed (or on PYTHONPATH).
This checks software behavior, not physical IEC timing.
"""
from pathlib import Path
from py65.devices.mpu6502 import MPU

HERE = Path(__file__).resolve().parent
data = (HERE / "partition-test.cvt").read_bytes()
labels = {}
for line in (HERE / "partition-test.lbl").read_text().splitlines():
    _, address, name = line.split()
    labels[name.lstrip(".")] = int(address, 16)

start = int.from_bytes(data[323:325], "little")
end = int.from_bytes(data[325:327], "little")
assert len(data) - 508 == end - start + 1
assert int.from_bytes(data[28:30], "little") == (len(data) - 508 + 253) // 254 + 1


def transaction(reply, eoi=True, failure=None):
    cpu = MPU()
    cpu.memory[start:start + len(data) - 508] = data[508:]
    cpu.memory[labels["_gp_device"]] = 9
    cpu.memory[labels["_gp_part"]] = 17
    buf = labels["_gp_reply"]
    cpu.memory[buf:buf + 64] = [0xCC] * 64
    cpu.memory[buf + 64] = 0xA5
    cpu.pc = labels["_gp_read"]
    cpu.stPushWord(0x02FF)  # RTS to $0300 is our stop marker
    commands, calls = [], []
    count = 0
    hooks = {labels["_InitForIO"], labels["_DoneWithIO"],
             0xFFB1, 0xFF93, 0xFFA8, 0xFFAE, 0xFFB4, 0xFF96, 0xFFA5, 0xFFAB}
    for _ in range(20000):
        if cpu.pc == 0x0300:
            break
        if cpu.pc not in hooks:
            cpu.step()
            continue
        pc = cpu.pc
        calls.append(pc)
        if pc == 0xFFA8:
            commands.append(cpu.a)
        if pc == 0xFFA5:
            cpu.a = reply[count] if count < len(reply) else 0
            count += 1
            cpu.memory[0x90] = 0x40 if eoi and count == len(reply) else 0
        if pc == failure:
            cpu.memory[0x90] = 0x80 if pc != 0xFFA5 else 2
        cpu.pc = (cpu.stPopWord() + 1) & 0xFFFF
    else:
        raise AssertionError("receive routine did not terminate")
    assert calls[0] == labels["_InitForIO"]
    assert calls[-1] == labels["_DoneWithIO"]
    assert cpu.memory[buf + 64] == 0xA5, "reply buffer overflow"
    assert (0xFFAE if failure in (0xFFB1, 0xFFA8) else 0xFFAB) in calls
    if failure is None:
        assert commands == list(b"G-P\x11\r")
    return cpu.a, bytes(cpu.memory[buf:buf + 64]), cpu.memory[labels["_gp_length"]]


for size in (1, 19, 31, 32, 64):
    payload = bytes((i * 7) & 255 for i in range(size))
    result, received, length = transaction(payload)
    assert (result, received[:size], length) == (0, payload, size)
assert transaction(bytes(65), eoi=False)[0] == 3
for fail in (0xFFB1, 0xFFA8, 0xFFB4, 0xFF96, 0xFFA5):
    assert transaction(bytes(32), failure=fail)[0] == 2
print("PASS: CVT length/block metadata; 11 simulated serial transactions, including")
print("binary NULs, final-byte EOI, 64-byte bound, failures, and I/O cleanup.")


def application(mode, observed=False, retry='clean'):
    """Run the actual C application with mock GEOS entry points and disk data."""
    cpu = MPU(pc=start)
    cpu.memory[start:start + len(data) - 508] = data[508:]
    cpu.memory[0x8489] = 9
    messages = []
    header_reads = 0
    table_reads = 0
    keys = iter((ord(mode), ord('s'), 13, 13))
    base = bytearray(256)
    base[144:160] = b"GEOS TEST       "
    base[173:189] = b"GEOS format V1.1"
    for _ in range(20000000):
        pc = cpu.pc
        if pc == 0xC22C:
            break
        if pc == labels['_get_ostype']:
            cpu.a, cpu.x = 0x40, 0
        elif pc == labels['_gp_read']:
            part = cpu.memory[labels['_gp_part']]
            reply = bytearray([4, 0, 10 if part == 255 else part]) + bytearray(b"GEOS TEST       ") + bytearray(13)
            if part != 255:
                table_reads += 1
                if table_reads == 266:
                    reply[4] |= 3
                    cpu.memory[0x39] = 0x80
            addr = labels['_gp_reply']
            cpu.memory[addr:addr + len(reply)] = reply
            cpu.memory[labels['_gp_length']] = len(reply)
            cpu.a, cpu.x = 0, 0
        elif pc == 0xC247:
            header_reads += 1
            cpu.memory[0x8200:0x8300] = base
            if header_reads == 2 or (header_reads == 3 and retry == 'bad'):
                if observed:
                    cpu.memory[0x82B2] = 0xA6  # actual hardware observation
                else:
                    cpu.memory[0x8291] |= 3  # E -> G, PR #19 signature
            if header_reads == 4:
                cpu.memory[0x39] = 0x80  # stop after two counted reads
            cpu.x = 0x23 if header_reads == 3 and retry == 'error' else 0
        elif pc == 0xC2A7:
            cpu.a, cpu.x = next(keys), 0
            cpu.memory[0x39] = 0
        elif pc == 0xC148:
            addr = cpu.memory[2] + 256 * cpu.memory[3]
            text = bytearray()
            while cpu.memory[addr]:
                text.append(cpu.memory[addr])
                addr += 1
            messages.append(text.decode('ascii'))
        elif pc == 0xC178:
            length = cpu.memory[2] + 256 * cpu.memory[3]
            addr = cpu.memory[4] + 256 * cpu.memory[5]
            cpu.memory[addr:addr + length] = [0] * length
        elif pc == 0xC15D:
            addr = cpu.x
            value = ((cpu.memory[addr] + 256 * cpu.memory[addr + 1]) << cpu.y) & 65535
            cpu.memory[addr:addr + 2] = value.to_bytes(2, 'little')
        elif pc == 0xC17E:  # MoveData
            src = cpu.memory[2] + 256 * cpu.memory[3]
            dst = cpu.memory[4] + 256 * cpu.memory[5]
            length = cpu.memory[6] + 256 * cpu.memory[7]
            cpu.memory[dst:dst + length] = cpu.memory[src:src + length]
        elif 0xC000 <= pc <= 0xC2FF:
            assert pc in (0xC139, 0xC124, 0xC14B, 0xC235, 0xC214, 0xC29E), hex(pc)
            cpu.x = 0
        else:
            cpu.step()
            continue
        cpu.pc = (cpu.stPopWord() + 1) & 0xFFFF
    else:
        raise AssertionError('application did not stop and return to desktop')
    assert ('Passes: 2   Reads: 2' if mode == 'h' else
            'Passes: 1   Reads: 266') in messages, messages[-15:]
    assert 'I/O errors: 0   Changed reads: 1' in messages
    assert ('Changed bytes: 1   OR $03: 0' if observed else
            'Changed bytes: 1   OR $03: 1') in messages
    expected = ('First: part 10 offset 178: $66 > $A6' if observed else
                'First: part 10 offset 145: $45 > $47')
    assert (expected if mode == 'h' else
            'First: part 10 offset 4: $45 > $47') in messages
    if mode == 'h':
        assert bytes(cpu.memory[0x8200:0x8300]) == base
        result = {'clean': 'Retry OK: 1 Bad: 0 I/O: 0',
                  'bad': 'Retry OK: 0 Bad: 1 I/O: 0',
                  'error': 'Retry OK: 0 Bad: 0 I/O: 1'}[retry]
        assert result in messages
        assert ('1 / 178 / $66 > $A6' if observed else '1 / 145 / $45 > $47') in messages
        assert 'Reference RAM guard: no change detected' in messages
    print(f'PASS: compiled {mode.upper()} mode detects injected corruption, counts reads, stops on a key,')
    print('preserves the first mismatch, and exits to desktop.')


application('h')
application('h', observed=True)
application('h', observed=True, retry='bad')
application('h', observed=True, retry='error')
application('t')
