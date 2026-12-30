#!/usr/bin/env python3
# glslangValidator (HLSL) -> SPIR-V per entry point, then:
#  * every storage image's declared format (glslang picks rgba32f/r32f for RWTexture) -> Unknown, so one module
#    serves rgba16f / r16f / r8 / r32f / rgba32f views; this needs the capabilities StorageImageRead/WriteWithoutFormat
#    (PengVIn requires both device features to start at all: crates/pengvin-vk/src/vk/context.rs:76-77).
#  * spirv-val, then write gen/spv.inc
import os, subprocess, struct, sys
here = os.path.dirname(os.path.abspath(__file__))
out = os.path.abspath(os.path.join(here, '..', 'gen'))
os.makedirs(out, exist_ok=True)
ENTRIES = ['Advect','Curl','Confine','Diverge','Clear1','Jacobi','Project','Predict','Transport','TrailStep',
           'OccTrail','OccFine','Noise','Light','Ambient','MarchCS','Compose','ComposeOut']
def patch(words):
    assert words[0] == 0x07230203
    res = words[:5]; i = 5; caps_done = False
    while i < len(words):
        op = words[i] & 0xffff; n = words[i] >> 16
        ins = list(words[i:i+n])
        if op == 25 and ins[7] == 2 and not (ins[3] == 1 and ins[8] == 3):
            ins[8] = 0   # OpTypeImage, Sampled == 2 (storage): format -> Unknown; the 2D r32f (LOWZ) is already right
        res += ins; i += n
        if op == 17 and not caps_done and ins[1] == 1:   # after OpCapability Shader
            res += [(2 << 16) | 17, 55, (2 << 16) | 17, 56]
            caps_done = True
    return res
tmp = '/tmp/drift-smoke/spv'; os.makedirs(tmp, exist_ok=True)
with open(os.path.join(out, 'spv.inc'), 'w') as f:
    for e in ENTRIES:
        p = os.path.join(tmp, e + '.spv')
        r = subprocess.run(['glslangValidator', '-D', '-e', e, '-S', 'comp', '-V', '--target-env', 'vulkan1.1',
                            '-o', p, os.path.join(here, 'fumee_vk.hlsl')], capture_output=True, text=True)
        if r.returncode:
            print(r.stdout, r.stderr); sys.exit(1)
        w = struct.unpack('<%dI' % (os.path.getsize(p) // 4), open(p, 'rb').read())
        w = patch(list(w))
        q = os.path.join(tmp, e + '.patched.spv'); open(q, 'wb').write(struct.pack('<%dI' % len(w), *w))
        v = subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', q], capture_output=True, text=True)
        if v.returncode:
            print(e, v.stdout, v.stderr); sys.exit(1)
        f.write('static const uint32_t spv_%s[] = {' % e + ','.join('0x%08x' % x for x in w) + '};\n')
        print('%-10s %6d bytes' % (e, len(w) * 4))
    f.write('struct SpvEntry{const char*name;const uint32_t*code;size_t words;};\nstatic const SpvEntry spv_table[] = {\n')
    for e in ENTRIES:
        f.write('  {"%s", spv_%s, sizeof(spv_%s)/4},\n' % (e, e, e))
    f.write('};\n')
