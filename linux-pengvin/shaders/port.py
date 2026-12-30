#!/usr/bin/env python3
# Turns the Windows mod's fumee.hlsl (D3D12, DXC) into fumee_vk.hlsl for glslang -> SPIR-V (Vulkan).
# Only binding attributes and explicit bounds checks are added; the algorithm text is unchanged.
import re, sys
src, dst = sys.argv[1], sys.argv[2]
s = open(src, encoding='utf-8').read()
def rep(a, b):
    global s
    assert a in s, a
    s = s.replace(a, b, 1)
rep('cbuffer C:register(b0){', '[[vk::binding(0,0)]] cbuffer C:register(b0){')
def tex(m):
    return '[[vk::binding(%d,0)]] %s %s:register(t%s);' % (1 + int(m.group(3)), m.group(1), m.group(2), m.group(3))
s = re.sub(r'(Texture[23]D<float4?>) (\w+):register\(t(\d+)\);', tex, s)
rep('RWTexture3D<float4> U4:register(u0); RWTexture3D<float> U1:register(u0); RWTexture2D<float4> U2:register(u0);\nRWTexture2D<float> UZ:register(u1);',
    '[[vk::binding(21,0)]] RWTexture3D<float4> U4:register(u0);\n[[vk::binding(21,0)]] RWTexture3D<float> U1:register(u0);\n[[vk::binding(21,0)]] RWTexture2D<float4> U2:register(u0);\n[[vk::binding(22,0)]] RWTexture2D<float> UZ:register(u1);')
rep('SamplerState L:register(s0); SamplerState W:register(s1);',
    '[[vk::binding(19,0)]] SamplerState L:register(s0); [[vk::binding(20,0)]] SamplerState W:register(s1);')
# D3D12 returns 0 for a Load outside the texture; Vulkan leaves it undefined, so say it.
rep('float4 F4(Texture3D<float4> t,int3 c){return t.Load(int4(c,0));}         // hors bornes : 0',
    'float4 F4(Texture3D<float4> t,int3 c){uint3 d;t.GetDimensions(d.x,d.y,d.z);if(any(c<0)||any(uint3(c)>=d))return 0;return t.Load(int4(c,0));} // outside: 0 (explicit on Vulkan)')
rep('float F1(Texture3D<float> t,int3 c){return t.Load(int4(c,0));}',
    'float F1(Texture3D<float> t,int3 c){uint3 d;t.GetDimensions(d.x,d.y,d.z);if(any(c<0)||any(uint3(c)>=d))return 0;return t.Load(int4(c,0));}')
open(dst, 'w', encoding='utf-8').write(s)
