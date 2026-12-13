# Compiler launcher (K64_GCC): rewrites a clang command line for GCC (mips64-elf) and runs it,
# inside WSL when the host is Windows. Usage: gccwrap.py <gcc> <wsl.exe|-> <distro|-> <clang> <args...>
import os, re, subprocess, sys
gcc_bin, wsl, distro, args = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
in_wsl = wsl != '-'
def unix(p):
    if not in_wsl:
        return p
    p = p.replace(chr(92), '/')
    m = re.match(r'^([A-Za-z]):/(.*)', p)
    return '/mnt/' + m.group(1).lower() + '/' + m.group(2) if m else p
cxx = os.path.basename(args[0]).startswith('clang++')
gcc, dep, it = [gcc_bin[:-3] + 'g++' if cxx else gcc_bin], None, iter(args[1:])
for a in it:
    if a.startswith('--target=') or a == '-MD':
        continue
    if a == '-MT':
        gcc += ['-MD', '-MT', next(it)]
    elif a == '-MF':
        dep = next(it)
        gcc += ['-MF', unix(dep)]
    elif a in ('-o', '-include'):
        gcc += [a, unix(next(it))]
    elif a.startswith('-I'):
        gcc.append('-I' + unix(a[2:]))
    elif a.startswith(('-fmacro-prefix-map=', '-ffile-prefix-map=', '-fdebug-prefix-map=')):
        k, v = a.split('=', 1)   # OLD=NEW: OLD es una ruta de Windows, a WSL
        o, n = v.rsplit('=', 1)
        gcc.append(k + '=' + unix(o) + '=' + n)
    elif a.endswith(('.c', '.cpp', '.cc', '.S')):
        gcc.append(unix(a))
    elif a == '-march=mips3':  # the same ISA, scheduled for the VR4300's pipeline
        gcc.append('-march=vr4300')
    elif not a.startswith('-W'):  # warning flags are clang's spelling
        gcc.append(a)
gcc += ['-w']
# mips64-elf binutils write n32 objects in the IRIX layout (local symbols after the globals),
# which ld.lld rejects ("invalid binding"): assemble with the mips-linux-gnu assembler instead
if 'mips64-elf' in gcc_bin:
    gcc += ['-B/usr/mips-linux-gnu/bin/']
if in_wsl:
    r = subprocess.call([wsl, '-d', distro, '--', 'bash', '-c', ' '.join("'" + x + "'" for x in gcc)])
else:
    r = subprocess.call(gcc)
if r == 0 and dep:
    with open(dep) as f:
        d = f.read()
    if in_wsl:  # back to Windows paths for ninja
        d = re.sub(r'/mnt/([a-z])/', lambda m: m.group(1).upper() + ':/', d)
    # gcc's own headers live with the toolchain: not dependencies of the build
    d = [p for p in d.replace(chr(92) + '\n', ' ').split() if not (in_wsl and p.startswith('/'))]
    with open(dep, 'w') as f:
        f.write(' '.join(d) + '\n')
sys.exit(r)
