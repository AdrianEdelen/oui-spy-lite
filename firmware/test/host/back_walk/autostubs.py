#!/usr/bin/env python3
"""test/host/back_walk/autostubs.py: what the walk does not build, made to answer zero.

  autostubs.py <out.s> <probe link's errors> <source dir>... -- <object>...

The screens call into the drivers, the radios, the link and the card, which the walk does not build
(build.sh). Each function and variable they use that nothing built defines, and that the C and C++
libraries do not either (the probe link's undefined symbols), is written here in assembly: a function
returns 0 and 0.0, or zeroed memory when its declaration returns a pointer or a reference (a table or a
name reads as empty, never NULL); a variable is zeroed memory. A function that returns a struct or a
class by value cannot be made so (its caller's copy would be left as it was): the build stops and names
it, for a stand-in in fake_*.cpp.

For arm64 and x86-64, Mach-O (macOS) and ELF (Linux), as $CXX builds (its -dumpmachine). What each symbol
became goes to stdout.
"""
import os
import re
import subprocess
import sys

ZERO_BYTES = 65536          # the memory a pointer stub points at, and each variable's


def die(msg):
    sys.stderr.write('autostubs: %s\n' % msg)
    sys.exit(1)


args = sys.argv[1:]
if '--' not in args or args.index('--') < 2:
    die('usage: autostubs.py <out.s> <probe link errors> <source dir>... -- <object>...')
k = args.index('--')
out_s, errs, srcdirs, objs = args[0], args[1], args[2:k], args[k + 1:]

cxx = os.environ.get('CXX', 'c++')
triple = subprocess.run(cxx.split() + ['-dumpmachine'], capture_output=True, text=True).stdout.strip()
macho = 'apple' in triple or 'darwin' in triple
if triple.startswith(('arm64', 'aarch64')):
    arch = 'a64'
elif triple.startswith(('x86_64', 'amd64')):
    arch = 'x64'
else:
    die('no stubs made for %r: arm64 and x86-64 only' % triple)

# ---------------------------------------------------------------- what is not defined
nm = os.environ.get('NM', 'nm')


def symbols(flags):
    names = set()
    for o in objs:
        r = subprocess.run([nm] + flags + [o], capture_output=True, text=True)
        if r.returncode:
            die('%s %s: %s' % (nm, o, r.stderr.strip()))
        for line in r.stdout.splitlines():
            f = line.split()
            if f and not line.endswith(':'):
                names.add(f[-1])
    return names


cand = sorted(symbols(['-u']) - symbols(['-g', '--defined-only']))

# the probe link's undefined symbols (the libraries' own are not among them): ld64, GNU ld and gold, lld
text = open(errs, errors='replace').read()
want = set()
for pat in (r'^\s*"(.+)", referenced from:\s*$', r"undefined reference to [`'](.+)'\s*$",
            r'undefined symbol: (.+?)\s*$'):
    want.update(m.group(1) for m in re.finditer(pat, text, re.M))
want |= {w[1:] for w in want if w.startswith('_')}

filt = [os.environ.get('CXXFILT', 'c++filt')] + (['-_'] if macho else [])
r = subprocess.run(filt, input=''.join(c + '\n' for c in cand), capture_output=True, text=True)
dem = [d.strip() for d in r.stdout.split('\n')]
if r.returncode or len(dem) < len(cand):
    die('%s failed: %s' % (' '.join(filt), r.stderr.strip()))
rows = []
for m, d in zip(cand, dem):
    bare = m[1:] if macho and m.startswith('_') else m
    if d in want or m in want or bare in want:
        rows.append((m, d, bare))

# ---------------------------------------------------------------- what each one is
src, heads = [], []
for d in srcdirs:
    for root, _, files in os.walk(d):
        for f in sorted(files):
            if f.endswith(('.h', '.hpp', '.c', '.cpp')):
                t = open(os.path.join(root, f), errors='replace').read()
                src.append(t)
                if f.endswith(('.h', '.hpp')):
                    heads.append(t)
src, heads = '\n'.join(src), '\n'.join(heads)
called = set(re.findall(r'\b([A-Za-z_]\w*)\s*\(', src))

# the structs, classes and unions the headers declare (a function returning one by value needs a stand-in)
agg = {'String', 'string', 'vector'}
agg.update(re.findall(r'\b(?:struct|class|union)\s+([A-Za-z_]\w*)\s*(?:final\s*)?(?::[^{;()]*)?\{', heads))
for m in re.finditer(r'\btypedef\s+(?:struct|union)\b[^{;]*\{', heads):
    i, depth = m.end(), 1
    while i < len(heads) and depth:
        depth += {'{': 1, '}': -1}.get(heads[i], 0)
        i += 1
    n = re.match(r'\s*([A-Za-z_]\w*)', heads[i:])
    if n:
        agg.add(n.group(1))

NOT_TYPE = {'extern', 'static', 'inline', 'virtual', 'const', 'volatile', 'struct', 'enum', 'class', 'union',
            'unsigned', 'signed', 'friend', 'explicit', 'constexpr', 'IRAM_ATTR', 'C'}


def returns(base):
    """'ptr', 'agg' or 'scalar': what base's declarations (headers first) say it returns."""
    kinds = set()
    for text in (heads, src):
        for m in re.finditer(r'^[ \t]*((?:extern\s+"C"\s+)?[A-Za-z_][\w:<>, \t\*&]*?[\s\*&])' + re.escape(base) +
                             r'\s*\(', text, re.M):
            pre = m.group(1)
            if re.search(r'\breturn\b|[=;#]', pre):
                continue
            words = [w for w in re.findall(r'[A-Za-z_]\w*', pre.replace('"C"', '')) if w not in NOT_TYPE]
            if not words:
                continue
            if '*' in pre or '&' in pre:
                kinds.add('ptr')
            elif words[-1] in agg:
                kinds.add('agg')
            else:
                kinds.add('scalar')
        if kinds:
            break
    if 'agg' in kinds:
        return 'agg'
    return 'ptr' if 'ptr' in kinds else 'scalar'


funcs, data, bad = [], [], []
for m, d, bare in rows:
    if '(' in d:
        base = re.sub(r'\(.*$', '', d).split('::')[-1].strip()
        kind = returns(base)
        if kind == 'agg':
            bad.append(d)
        funcs.append((m, d, kind))
    elif bare in called:
        funcs.append((m, d, returns(bare)))
    else:
        data.append((m, d))
if bad:
    die('these return a struct or class by value, which a stub cannot give back: stand them in in '
        'test/host/back_walk/fake_*.cpp\n  ' + '\n  '.join(bad))

# ---------------------------------------------------------------- the assembly
zero = '_autostub_zero' if macho else 'autostub_zero'
lines = ['.text']
for m, d, kind in funcs:
    lines.append('.globl %s' % m)
    if not macho:
        lines.append('.type %s, %s' % (m, '%function' if arch == 'a64' else '@function'))
    if arch == 'a64':
        lines += ['.p2align 2', '%s:' % m]
        if kind == 'ptr':
            lines += (['  adrp x0, %s@PAGE' % zero, '  add x0, x0, %s@PAGEOFF' % zero] if macho else
                      ['  adrp x0, %s' % zero, '  add x0, x0, :lo12:%s' % zero])
        else:
            lines.append('  mov x0, #0')
        lines += ['  mov x1, #0', '  fmov d0, xzr', '  fmov d1, xzr', '  ret']
    else:
        lines += ['.p2align 4', '%s:' % m]
        lines.append('  leaq %s(%%rip), %%rax' % zero if kind == 'ptr' else '  xorl %eax, %eax')
        lines += ['  xorl %edx, %edx', '  xorps %xmm0, %xmm0', '  xorps %xmm1, %xmm1', '  ret']
    if not macho:
        lines.append('.size %s, .-%s' % (m, m))
if macho:
    lines += ['.zerofill __DATA,__bss,%s,%d,4' % (zero, ZERO_BYTES)]
    for m, d in data:
        lines += ['.globl %s' % m, '.zerofill __DATA,__bss,%s,%d,4' % (m, ZERO_BYTES)]
else:
    lines += ['.bss', '.p2align 4', '%s:' % zero, '  .zero %d' % ZERO_BYTES]
    for m, d in data:
        lines += ['.globl %s' % m, '.type %s, %%object' % m, '.size %s, %d' % (m, ZERO_BYTES), '.p2align 4',
                  '%s:' % m, '  .zero %d' % ZERO_BYTES]
    lines.append('.section .note.GNU-stack,"",%progbits')
open(out_s, 'w').write('\n'.join(lines) + '\n')

for m, d, kind in funcs:
    print('%-6s %s' % ('ptr' if kind == 'ptr' else 'zero', d))
for m, d in data:
    print('%-6s %s' % ('data', d))
print('%d functions, %d variables (%s)' % (len(funcs), len(data), triple))
