"""Exercise real resource rules without a cross compiler or SDK headers."""
import argparse
import hashlib
import binascii
from pathlib import Path
import subprocess
import struct
import tempfile
import re
import time

p = argparse.ArgumentParser()
p.add_argument('--rez', required=True)
p.add_argument('--module', required=True)
p.add_argument('--generator', default='Unix Makefiles')
a = p.parse_args()
rez, module = Path(a.rez).resolve(), Path(a.module).resolve()
version = tuple(map(int, re.search(r'(\d+)\.(\d+)', subprocess.check_output(['cmake', '--version'], text=True)).groups()))
depfiles = ('Ninja' in a.generator and version >= (3, 20)) or ('Makefiles' in a.generator and version >= (3, 20)) or (('Visual Studio' in a.generator or a.generator == 'Xcode') and version >= (3, 21))
def resource_payload(path):
    binary = path.read_bytes()
    assert 0 < binary[1] <= 63
    assert struct.unpack_from('>H', binary, 124)[0] == binascii.crc_hqx(binary[:124], 0)
    data_size, resource_size = struct.unpack_from('>II', binary, 83)
    start = 128 + ((data_size + 127)//128)*128
    fork = binary[start:start+resource_size]
    assert len(fork) == resource_size and resource_size > 0
    data_offset = struct.unpack_from('>I', fork, 0)[0]
    payload_size = struct.unpack_from('>I', fork, data_offset)[0]
    return fork[data_offset+4:data_offset+4+payload_size]

def run(*args, cwd=None):
    subprocess.run([str(x) for x in args], cwd=cwd, check=True)
with tempfile.TemporaryDirectory(prefix='Rez build ') as tmp:
    root = Path(tmp)
    source, build = root/'source', root/'build'
    source.mkdir()
    for sub, value in [('a', '01'), ('b', '02')]:
        (source/sub).mkdir()
        (source/sub/'Icons.r').write_text('#if 0\n#include "inactive-missing.r"\n#else\n#define HEADER "nested.r"\n#include HEADER\n#endif\n')
        (source/sub/'nested.r').write_text(f'data \'TEST\' (128) {{ $"{value}" }};\n')
    (source/'main.c').write_text('int main(void) {return 0;}\n')
    outputs = [build/'CMakeFiles'/f'{target}.rez'/hashlib.sha256(str(source/rel).encode()).hexdigest()/'resource.rsrc.bin'
               for target, rel in [('One','a/Icons.r'), ('One','b/Icons.r'), ('Two','a/Icons.r'), ('Driver','a/Icons.r'), ('Driver','b/Icons.r')]]
    (source/'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.16)
project(ResourceRules C)
set(CMAKE_SYSTEM_NAME RetroPPC)
set(REZ "{rez}")
set(REZ_TEMPLATES_PATH "{source}")
include("{module}")
add_application(One main.c a/Icons.r b/Icons.r a/Icons.r)
add_application(Two main.c a/Icons.r)
add_ndrv(Driver KIND GENERIC main.c a/Icons.r b/Icons.r a/Icons.r)
add_custom_target(Resources DEPENDS {' '.join('"'+str(x)+'"' for x in outputs)})
''')
    run('cmake', '-S', source, '-B', build, '-G', a.generator)
    run('cmake', '--build', build, '--target', 'Resources', '--parallel', '4')
    assert all(x.exists() for x in outputs)
    assert [resource_payload(x) for x in outputs] == [b'\x01', b'\x02', b'\x01', b'\x01', b'\x02']
    before = [(x.read_bytes(), x.stat().st_mtime_ns) for x in outputs]
    run('cmake', '--build', build, '--target', 'Resources', '--parallel', '4')
    if depfiles:
        assert before == [(x.read_bytes(), x.stat().st_mtime_ns) for x in outputs]
    time.sleep(1.1)
    (source/'a/nested.r').write_text('data \'TEST\' (128) { $"03" };\n')
    run('cmake', '--build', build, '--target', 'Resources', '--parallel', '4')
    after = [(x.read_bytes(), x.stat().st_mtime_ns) for x in outputs]
    assert before[0][0] != after[0][0] and before[2][0] != after[2][0]
    for index in (0, 2, 3):
        assert resource_payload(outputs[index]) == b'\x03'
    assert before[1][0] == after[1][0]
    if depfiles:
        assert before[1] == after[1]
    # $$read records the actual binary path, including Make-special characters.
    raw = root/'raw #$.dat'
    raw.write_bytes(b'original')
    read_source = source/'read.r'
    read_source.write_text('data \'READ\' (128) { $$read("'+str(raw)+'") };\n')
    read_dep = root/'read.d'
    run(rez, read_source, '-o', root/'read.bin', '--depfile', read_dep)
    escaped = str(raw).replace('$', '$$').replace(' ', '\\ ').replace('#', '\\#')
    assert escaped in read_dep.read_text()
    def resource_fork(path):
        binary = path.read_bytes()
        data_size, resource_size = struct.unpack_from('>II', binary, 83)
        start = 128 + ((data_size + 127)//128)*128
        return binary[start:start+resource_size]
    original_read = resource_fork(root/'read.bin')
    assert b'original' in original_read
    raw.write_bytes(b'changed')
    run(rez, read_source, '-o', root/'read.bin', '--depfile', read_dep)
    changed_read = resource_fork(root/'read.bin')
    assert b'changed' in changed_read and original_read != changed_read
    raw.unlink()
    missing = subprocess.run([str(rez), str(read_source), '-o', str(root/'read.bin'), '--depfile', str(read_dep)])
    assert missing.returncode and not read_dep.exists()
    # CLI records all binary inputs, and failed compilation removes stale deps.
    dep = root/'result.d'
    run(rez, outputs[0], '--copy', outputs[1], '--data', outputs[2], '-o', root/'combined.bin', '--depfile', dep)
    text = dep.read_text()
    assert all(str(x).replace(' ', '\\ ') in text for x in outputs[:3])
    bad = source/'bad.r'
    bad.write_text('#include "missing-file.r"\n')
    result = subprocess.run([str(rez), str(bad), '-o', str(root/'bad.bin'), '--depfile', str(dep)])
    assert result.returncode and not dep.exists()
print('Resource collision, nested rebuild, no-op, binary input and failure checks passed')
