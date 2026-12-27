#!/usr/bin/env python3
"""G327 and G292: what the _a sample opcodes and unaligned loads do on this board. One compute job per case.

  sample_adjust_probe.py texels       the texture's texels one by one, written by the CPU: as a plain load and as image_load read them,
                                      and what a shader's stores leave in memory
  sample_adjust_probe.py control      texels, then ordinary samples against a model of the filter: the harness itself. Every step
                                      below runs it first and says nothing when it fails
  sample_adjust_probe.py adjust       0xa0 against 0x20 and 0xa5 against 0x25, S# dword 3 bits 12-29 clear and set
  sample_adjust_probe.py loads        dwords, dwordx2, dwordx4, shorts and bytes at every byte offset, Linux's mode
  sample_adjust_probe.py loads-align  the same with SH_MEM_CONFIG DWORD alignment on the probe's own VMID (kernel patch 0041)
  sample_adjust_probe.py danger FORM  ONE form from 0xa8 up (a8 ad b0 b5 c0 c8 d0). MAY HANG THE BOARD: a title hung on these.
                                      Needs SAMPLE_ADJUST_I_KNOW=1; run last, one form per run, the kernel log watched.
  sample_adjust_probe.py build DIR    assembles every shader into DIR and runs nothing (a check on a machine without the GPU)

Refuses to start while a game runs. Needs llvm-mc and llvm-objcopy (LLVM_BIN) and a C compiler with the libdrm headers.
Exit: 0 every case ran and the control agreed; the verdict lines say what was found. 1 a job failed: stop and read dmesg.
"""
from pathlib import Path
import os
import struct
import subprocess
import sys

here = Path(__file__).resolve().parent
out = Path(os.environ.get('PROBE_OUT', here.parents[1] / '_Build/instruction-tests/sample-adjust'))
LLVM = os.environ.get('LLVM_BIN', '')
PROBE = out / 'integer-patch-probe'
W, H = 64, 4
TEX, SRC, STORE = 0x1000, 0x2000, 0x3000  # in the harness's buffer: a 64 x 4 texture of 256-byte rows, the bytes the loads read (both
# written by the CPU), and where the store test writes
BUILD_ONLY = False


def tool(name):
    return str(Path(LLVM) / name) if LLVM else name


def sh(*args, **kw):
    return subprocess.run([str(a) for a in args], check=True, **kw)


def assemble(name, asm, wave, flag=False):
    """The shader's words. flag: bit 0 of the one MIMG's first dword is set (opcode bit 7), the _a form of the opcode."""
    src = out / f'{name}-w{wave}.s'
    src.write_text(asm)
    obj, code = src.with_suffix('.o'), src.with_suffix('.bin')
    mode = '+wavefrontsize64,-wavefrontsize32' if wave == 64 else '+wavefrontsize32,-wavefrontsize64'
    sh(tool('llvm-mc'), '-triple=amdgcn', '-mcpu=gfx1013', f'-mattr={mode}', '-filetype=obj', src, '-o', obj)
    sh(tool('llvm-objcopy'), '-O', 'binary', '--only-section=.text', obj, code)
    words = list(struct.unpack(f'<{code.stat().st_size // 4}I', code.read_bytes()))
    if flag:
        mimg = words.index(0xbf800000 | 0x5a5) + 1  # the s_nop marker in front of the sample
        assert words[mimg] >> 26 == 0x3c and words[mimg] & 1 == 0, (name, hex(words[mimg]))
        words[mimg] |= 1
        code.write_bytes(struct.pack(f'<{len(words)}I', *words))
    return code


def run(name, code, wave, align=False, fill=None, dump=None):
    """fill: (offset, bytes) the CPU writes before the job. dump: (offset, size), returned as well: the CPU's view after it."""
    if BUILD_ONLY:
        return None
    result = code.with_suffix('.out')
    env = dict(os.environ, PROBE_ALIGN='1' if align else '0')
    env.pop('PROBE_FILL', None)
    env.pop('PROBE_DUMP', None)
    if fill:
        code.with_suffix('.fill').write_bytes(fill[1])
        env['PROBE_FILL'] = f"{fill[0]:#x}:{code.with_suffix('.fill')}"
    if dump:
        env['PROBE_DUMP'] = f"{dump[0]:#x}:{dump[1]}:{code.with_suffix('.dump')}"
    try:
        r = subprocess.run([str(PROBE), str(code), '-', str(wave), str(result), '32'], capture_output=True, text=True, timeout=20, env=env)
    except subprocess.TimeoutExpired:
        print(f'{name} wave{wave}: NO ANSWER in 20 s\nSTOP: no further case. Read dmesg before anything else.')
        sys.exit(1)
    if r.returncode:
        print(f'{name} wave{wave}: JOB FAILED ({r.returncode})\n{r.stdout}{r.stderr}')
        print('STOP: no further case. Read dmesg before anything else.')
        sys.exit(1)
    if align and 'alignment mode DWORD' not in r.stdout:
        print(r.stdout, 'the harness did not set the mode')
        sys.exit(1)
    return (result.read_bytes(), code.with_suffix('.dump').read_bytes()) if dump else result.read_bytes()


def texel(kind, x, y):
    # ramp: the filtered value is the coordinate itself, so a shift shows as a number. mix: neighbours far apart.
    return float(x + W * y) if kind == 'ramp' else float((x * 37 + y * 101 + x * y * 7) % 251)


def written(kind):
    return struct.pack(f'<{W * H}f', *(texel(kind, x, y) for y in range(H) for x in range(W)))


def float_bits(value):
    return f'{struct.unpack("<I", struct.pack("<f", value))[0]:#x}'


# T#: 32_FLOAT, 64 x 4, linear, 2D, one level.
TEXTURE = [f's_add_u32 s4, s0, {TEX:#x}', 's_addc_u32 s5, s1, 0', 's_lshr_b64 s[8:9], s[4:5], 8', 's_and_b32 s9, s9, 0xff',
           's_or_b32 s9, s9, 0xc1600000', 's_mov_b32 s10, 0x8000c00f', 's_mov_b32 s11, 0x90000fac', 's_mov_b32 s12, 0',
           's_mov_b32 s13, 0x400000', 's_mov_b32 s14, 0', 's_mov_b32 s15, 0']


def texel_shader(way, y):
    """Lane x reads texel (x, y): with a plain load of its address, or with image_load."""
    read = (['v_lshlrev_b32_e32 v4, 2, v0', 'global_load_dword v10, v4, s[4:5]'] if way == 'load' else
            [f'v_mov_b32_e32 v5, {y}', 'v_mov_b32_e32 v4, v0', 'image_load v10, [v4, v5], s[8:15] dmask:0x1 dim:SQ_RSRC_IMG_2D'])
    row = [f's_add_u32 s4, s0, {TEX + 256 * y:#x}', 's_addc_u32 s5, s1, 0'] if way == 'load' else []
    return '\n'.join(TEXTURE + row + ['v_lshlrev_b32_e32 v1, 2, v0', 'v_mov_b32_e32 v10, 0x7fc0dead'] + read +
                     ['s_waitcnt vmcnt(0)', 'global_store_dword v1, v10, s[2:3]', 's_endpgm']) + '\n'


def store_shader():
    """Lane x stores x + 64 y for the 4 rows of its column, each row through a base address of its own."""
    asm = ['v_cvt_f32_u32_e32 v3, v0', 'v_lshlrev_b32_e32 v1, 2, v0']
    for y in range(H):
        asm += [f'v_add_f32_e32 v2, {float_bits(float(W * y))}, v3', f's_add_u32 s4, s0, {STORE + 256 * y:#x}', 's_addc_u32 s5, s1, 0',
                'global_store_dword v1, v2, s[4:5]']
    return '\n'.join(asm + ['s_waitcnt_vscnt null, 0', 'global_store_dword v1, v3, s[2:3]', 's_endpgm']) + '\n'


def differences(got, want):
    """Per row the texels that are not the wanted ones, and where in the row their values belong when that is one rule."""
    lines = []
    for y in range(H):
        have, right = got[W * y:W * y + W], want[W * y:W * y + W]
        bad = [x for x in range(W) if have[x] != right[x]]
        if bad:
            moved = {x ^ right.index(have[x]) if have[x] in right else None for x in range(W)}
            rule = f'every texel holds that of x XOR {moved.pop()}' if len(moved) == 1 and None not in moved else 'no single rule'
            lines.append(f'  row {y}: {len(bad)} of {W} texels differ, first x {bad[0]}: {have[bad[0]]}, not {right[bad[0]]}; {rule}')
    return lines


def texels():
    """What image_load reads, by kind of texture. Stops when plain memory is not what the CPU wrote."""
    seen = {}
    memory_good = True
    for kind in ('ramp', 'mix'):
        want = struct.unpack(f'<{W * H}f', written(kind))
        for way in ('load', 'image'):
            rows = [run(f'texels-{kind}-{way}-{y}', assemble(f'texels-{kind}-{way}-{y}', texel_shader(way, y), 64), 64, fill=(TEX, written(kind)))
                    for y in range(H)]
            if None in rows:
                continue
            got = struct.unpack(f'<{W * H}f', b''.join(rows))
            lines = differences(got, want)
            name = 'a plain load' if way == 'load' else 'image_load'
            print(f'texels {kind}: {name} ' + ('reads every texel as written' if not lines else 'reads OTHER texels:\n' + '\n'.join(lines)))
            if way == 'load':
                memory_good &= not lines
            else:
                seen[kind] = got
    result = run('texels-store', assemble('texels-store', store_shader(), 64), 64, dump=(STORE, 4 * W * H))
    if result is None:
        return None
    lines = differences(struct.unpack(f'<{W * H}f', result[1]), struct.unpack(f'<{W * H}f', written('ramp')))
    print("texels: a shader's stores " + ('land where they should' if not lines else 'land ELSEWHERE (CPU view):\n' + '\n'.join(lines)))
    if not memory_good:
        print('VERDICT texels: a plain load does not read what the CPU wrote; nothing else here means anything')
        sys.exit(1)
    return seen


def coordinate(lane):
    return lane * 0.93 + 0.37, 0.6 + 0.8 * (lane & 3)  # in texels, off the texel centres


def sample_shader(op, dword3):
    """Every lane samples once at its own coordinate."""
    ops = {'20': ('image_sample v10, [v6, v7]', ''),
           '25': ('image_sample_b v10, [v5, v6, v7]', 'v_mov_b32 v5, 0'),
           '28': ('image_sample_c v10, [v5, v6, v7]', 'v_mov_b32 v5, 0.5'),
           '2d': ('image_sample_c_b v10, [v4, v5, v6, v7]', 'v_mov_b32 v4, 0\nv_mov_b32 v5, 0.5'),
           '30': ('image_sample_o v10, [v5, v6, v7]', 'v_mov_b32 v5, 0'),
           '35': ('image_sample_b_o v10, [v4, v5, v6, v7]', 'v_mov_b32 v4, 0\nv_mov_b32 v5, 0'),
           '40': ('image_gather4 v[10:13], [v6, v7]', ''),
           '48': ('image_gather4_c v[10:13], [v5, v6, v7]', 'v_mov_b32 v5, 0.5'),
           '50': ('image_gather4_o v[10:13], [v5, v6, v7]', 'v_mov_b32 v5, 0')}
    text, setup = ops[op]
    compare = '0x7000' if op in ('28', '2d', '48') else '0'  # DEPTH_COMPARE_FUNC always: the compare itself is not the question
    asm = ['v_cvt_f32_u32_e32 v3, v0', 'v_lshlrev_b32_e32 v1, 2, v0'] + TEXTURE
    asm += [
            # S#: clamp to the last texel, bilinear, no mip filter.
            f's_mov_b32 s16, {0x92 | int(compare, 16):#x}', 's_mov_b32 s17, 0', 's_mov_b32 s18, 0x500000', f's_mov_b32 s19, {dword3:#x}',
            # u = (lane * 0.93 + 0.37) / 64, v = (0.6 + 0.8 * (lane & 3)) / 4
            f'v_mul_f32_e32 v6, {struct.unpack("<I", struct.pack("<f", 0.93 / W))[0]:#x}, v3',
            f'v_add_f32_e32 v6, {struct.unpack("<I", struct.pack("<f", 0.37 / W))[0]:#x}, v6',
            'v_and_b32_e32 v7, 3, v0', 'v_cvt_f32_u32_e32 v7, v7',
            f'v_mul_f32_e32 v7, {struct.unpack("<I", struct.pack("<f", 0.8 / H))[0]:#x}, v7',
            f'v_add_f32_e32 v7, {struct.unpack("<I", struct.pack("<f", 0.6 / H))[0]:#x}, v7', setup,
            'v_mov_b32_e32 v10, 0x7fc0dead', 's_nop 0x5a5', f'{text}, s[8:15], s[16:19] dmask:0x1 dim:SQ_RSRC_IMG_2D',
            's_waitcnt vmcnt(0)', 'global_store_dword v1, v10, s[2:3]', 's_endpgm']
    return '\n'.join(asm) + '\n'


def model(seen):
    """Bilinear with clamped edges and the hardware's 8-bit weights, of the texels image_load read."""
    values = []
    for lane in range(64):
        x, y = coordinate(lane)
        x, y = x - 0.5, y - 0.5
        x0, y0 = int(x // 1), int(y // 1)
        fx, fy = round((x - x0) * 256) / 256, round((y - y0) * 256) / 256
        at = lambda i, j: seen[W * min(max(j, 0), H - 1) + min(max(i, 0), W - 1)]
        values.append((at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy)
    return values


def sampled(kind, op, dword3, wave, flag=False):
    name = f'{kind}-{int(op, 16) | (0x80 if flag else 0):02x}-{dword3:08x}'
    data = run(name, assemble(name, sample_shader(op, dword3), wave, flag), wave, fill=(TEX, written(kind)))
    return data and struct.unpack('<64f', data)


def control():
    seen = texels()
    good = True
    for kind in ('ramp', 'mix'):
        for wave in (32, 64):
            got = sampled(kind, '20', 0, wave)
            if got is None:
                continue
            worst = max(abs(a - b) for a, b in zip(got, model(seen[kind])))
            limit = 0.5 if kind == 'ramp' else 3.0
            print(f'control {kind} wave{wave}: 0x20 is within {worst:.3f} of the filtered texels (limit {limit})')
            good &= worst <= limit
    if not good:
        print('VERDICT control: the harness does not sample as modelled; nothing else here means anything')
        sys.exit(1)


BITS = (0, 0x3ffff000, 0x00001000, 0x0000f000, 0x000ff000, 0x0ff00000, 0x30000000)


def compare(plain, flag_name, bits):
    same = True
    for kind in ('ramp', 'mix'):
        for wave in (32, 64):
            base = sampled(kind, plain, 0, wave)
            for dword3 in bits:
                for flag in (False, True):
                    got = sampled(kind, plain, dword3, wave, flag)
                    if got is None or (dword3 == 0 and not flag):
                        continue
                    bad = [i for i in range(64) if struct.pack('<f', got[i]) != struct.pack('<f', base[i])]
                    what = f'0x{int(plain, 16) | (0x80 if flag else 0):02x} dword3 {dword3:#010x} {kind} wave{wave}'
                    if bad:
                        same = False
                        i = bad[0]
                        print(f'{what}: {len(bad)} of 64 lanes DIFFER from 0x{plain}; lane {i}: {got[i]:.4f}, not {base[i]:.4f}')
                    else:
                        print(f'{what}: equal to 0x{plain}, 64 of 64')
    if not BUILD_ONLY:
        print(f'VERDICT {flag_name}: ' + ('EQUAL in every case: the flag and bits 12-29 do nothing visible here' if same else
                                         'DIFFERENT: see the lines above for which of the flag and the bits does it'))


def load_shader(op, component):
    """Lane i reads at byte offset i of a block whose byte n is n, and keeps dword `component` of the result."""
    text = {'buffer_dword': 'buffer_load_dword v10, v0, s[8:11], 0 offen', 'buffer_dwordx2': 'buffer_load_dwordx2 v[10:11], v0, s[8:11], 0 offen',
            'buffer_dwordx4': 'buffer_load_dwordx4 v[10:13], v0, s[8:11], 0 offen', 'buffer_ushort': 'buffer_load_ushort v10, v0, s[8:11], 0 offen',
            'buffer_ubyte': 'buffer_load_ubyte v10, v0, s[8:11], 0 offen', 'global_dword': 'global_load_dword v10, v0, s[4:5]',
            'global_dwordx2': 'global_load_dwordx2 v[10:11], v0, s[4:5]', 'global_dwordx4': 'global_load_dwordx4 v[10:13], v0, s[4:5]',
            'global_ushort': 'global_load_ushort v10, v0, s[4:5]', 'global_ubyte': 'global_load_ubyte v10, v0, s[4:5]'}[op]
    return f'''v_lshlrev_b32_e32 v1, 2, v0
s_add_u32 s4, s0, {SRC:#x}
s_addc_u32 s5, s1, 0
s_mov_b32 s8, s4
s_and_b32 s9, s5, 0xffff
s_mov_b32 s10, 0x100
s_mov_b32 s11, 0x31016fac
{text}
s_waitcnt vmcnt(0)
global_store_dword v1, v{10 + component}, s[2:3]
s_endpgm
'''


def loads(align):
    block = bytes(range(256))
    verdicts = {}
    for op in ('dword', 'dwordx2', 'dwordx4', 'ushort', 'ubyte'):
        size = {'ushort': 2, 'ubyte': 1}.get(op, 4)
        for family in ('buffer', 'global'):
            for component in range({'dwordx2': 2, 'dwordx4': 4}.get(op, 1)):
                for wave in (32, 64):
                    name = f'load-{family}-{op}-{component}{"-align" if align else ""}'
                    data = run(name, assemble(name, load_shader(f'{family}_{op}', component), wave), wave, align, fill=(SRC, block))
                    if data is None:
                        continue
                    got = struct.unpack('<64I', data)
                    read = lambda at: int.from_bytes(block[at:at + size], 'little')
                    rules = {'exact bytes': lambda i: read(i + 4 * component), 'dword below': lambda i: read((i & ~3) + 4 * component),
                             'element below': lambda i: read((i & ~(size - 1)) + 4 * component)}
                    fits = [rule for rule, f in rules.items() if all(got[i] == f(i) for i in range(64))]
                    verdicts.setdefault((family, op), set()).add(' or '.join(fits) if fits else 'NO RULE: lanes 0-7 ' + ' '.join(f'{v:08x}' for v in got[:8]))
    for (family, op), rule in sorted(verdicts.items()):
        print(f'VERDICT {"align" if align else "Linux mode"} {family}_load_{op}: {" / ".join(sorted(rule))}')


def danger(form):
    plain = f'{int(form, 16) & 0x7f:02x}'
    if form not in ('a8', 'ad', 'b0', 'b5', 'c0', 'c8', 'd0'):
        sys.exit('danger: one of a8 ad b0 b5 c0 c8 d0')
    if os.environ.get('SAMPLE_ADJUST_I_KNOW') != '1' and not BUILD_ONLY:
        sys.exit('danger: this may hang the board (a title hung on these forms). SAMPLE_ADJUST_I_KNOW=1 to run it.')
    # One job of each: the ordinary form first, then the flagged one, nothing after it.
    base = sampled('ramp', plain, 0, 64)
    print(f'0x{plain}: lanes 0-3 {base and base[:4]}; now 0x{form}', flush=True)
    os.sync()
    got = sampled('ramp', plain, 0, 64, True)
    if got is not None:
        same = struct.pack('<64f', *got) == struct.pack('<64f', *base)
        print(f'VERDICT 0x{form}: ran, ' + (f'EQUAL to 0x{plain}' if same else f'DIFFERENT from 0x{plain}: lanes 0-3 {got[:4]}'))


def main():
    global BUILD_ONLY, out
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    step = sys.argv[1]
    if step == 'build':
        BUILD_ONLY = True
        out = Path(sys.argv[2])
        out.mkdir(parents=True, exist_ok=True)
        control()
        compare('20', '0xa0', BITS)
        compare('25', '0xa5', BITS)
        loads(False)
        for form in ('a8', 'ad', 'b0', 'b5', 'c0', 'c8', 'd0'):
            danger(form)
        print(f'{len(list(out.glob("*.bin")))} shaders assembled')
        return
    sys.path.insert(0, str(here))
    from test_atomic_patches import ensure_idle
    ensure_idle()
    out.mkdir(parents=True, exist_ok=True)
    flags = subprocess.run(['pkg-config', '--cflags', 'libdrm'], capture_output=True, text=True).stdout.split() or ['-I/usr/include/libdrm']
    sh(os.environ.get('CC', 'cc'), '-std=gnu11', '-O2', here / 'integer_patch_probe.c', '-o', PROBE, *flags, '-lm')
    if step == 'texels':
        texels()
    elif step == 'control':
        control()
    elif step == 'adjust':
        control()
        compare('20', '0xa0', BITS)
        compare('25', '0xa5', BITS)
    elif step in ('loads', 'loads-align'):
        control()
        loads(step == 'loads-align')
    elif step == 'danger' and len(sys.argv) == 3:
        control()
        danger(sys.argv[2])
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
