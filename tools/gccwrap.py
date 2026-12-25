# Compiler launcher (K64_GCC): rewrites a clang command line for GCC (mips64-elf) and runs it,
# natively or inside WSL. Usage: gccwrap.py <gcc> <wsl.exe> <distro> [--fix4300] <clang> <args...>
#                                 native: gccwrap.py <gcc> - <llvm-objcopy> [--fix4300] <clang> <args...>
import os, re, subprocess, sys
gcc_bin, wsl, distro, args = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
in_wsl = wsl != '-'
fix4300 = args[0] == '--fix4300'
if fix4300:
    args = args[1:]
def unix(p):
    if not in_wsl:
        return p
    p = p.replace(chr(92), '/')
    m = re.match(r'^([A-Za-z]):/(.*)', p)
    return '/mnt/' + m.group(1).lower() + '/' + m.group(2) if m else p
cxx = os.path.basename(args[0]).startswith('clang++')
base = gcc_bin[:-4] if gcc_bin.lower().endswith('.exe') else gcc_bin
gcc, dep, out, it = [base[:-3] + 'g++' if cxx else gcc_bin], None, None, iter(args[1:])
for a in it:
    if a.startswith('--target=') or a == '-MD':
        continue
    if a == '-MT':
        gcc += ['-MD', '-MT', next(it)]
    elif a == '-MF':
        dep = next(it)
        gcc += ['-MF', unix(dep)]
    elif a in ('-o', '-include'):
        v = next(it)
        if a == '-o':
            out = v
        gcc += [a, unix(v)]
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
gcc += ['-w', '-mfix4300' if fix4300 else '-mno-fix4300']
# mips64-elf binutils write n32 objects in the IRIX layout (local symbols after the globals),
# which ld.lld rejects ("invalid binding"): in WSL assemble with the mips-linux-gnu assembler instead,
# natively let llvm-objcopy rewrite the symbol table (no second binutils to install)
if in_wsl and 'mips64-elf' in gcc_bin:
    gcc += ['-B/usr/mips-linux-gnu/bin/']
if in_wsl:
    r = subprocess.call([wsl, '-d', distro, '--', 'bash', '-c', ' '.join("'" + x + "'" for x in gcc)])
else:
    r = subprocess.call(gcc)
    if r == 0 and out and '-c' in gcc:
        r = subprocess.call([distro, out])
        if r != 0:                     # no half-converted object for ninja to find
            os.remove(out)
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
