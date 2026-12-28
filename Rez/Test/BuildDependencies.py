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
print('Resource collision, CRC, exact payload and no-op checks passed')
