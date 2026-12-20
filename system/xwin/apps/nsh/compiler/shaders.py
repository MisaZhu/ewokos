"""Lower the trusted Gallery WGSL subset to CPU kernels at build time.

WGSL and C++ share expression precedence for the arithmetic in these programs.
Keep the actual expressions, lower typed declarations and swizzles and use
overloaded functions/operators in shader.cpp. Never run this on guest input.
"""
import re
from pathlib import Path

code = Path("res/gallery/demos/Shaders.tsx").read_text()
programs = {}
for name, src in re.findall(r'const (\w+) = /\* wgsl \*/ `([^`]+)`;', code):
    src = re.sub(r'\$\{(\w+)\}', lambda m: programs[m[1]], src)
    programs[name] = src

print("// Generated from Gallery WGSL by compiler/shaders.py")
kernels = []
for name, src in programs.items():
    if 'fn shade(' not in src:
        continue
    print("namespace", name, "{")
    print('constexpr char source[] = R"wgsl('+src+')wgsl";')
    body = re.sub('//.*','',src)
    struct = re.search(r'struct Uniforms \{([^}]+)\}',body)
    fields = []
    if struct:
        for field in struct[1].split(','):
            key, ty = field.strip().split(': ')
            assert ty in ('vec2f','vec4f','f32')
            fields.append((key,ty))
        body = body.replace(struct[0], '')
    print("struct Uniforms {")
    for key, ty in fields:
        print("    ",ty,key+";")
    print("};\nstruct Kernel {\n    Parameters nsh;\n    Uniforms uniforms;")
    def function(m):
        args = ', '.join(t+' '+k for k,t in re.findall(r'(\w+): (\w+)', m[2]))
        return m[3]+' '+m[1]+'('+args+')'
    body = re.sub(r'fn (\w+)\((.*?)\) -> (\w+)', function, body)
    body = re.sub(r'\b(var|let)\b','auto',body)
    body = re.sub(r'(\b\d+\.\d+)\b',r'\1f',body)
    body = body.replace('bitcast<vec2u>(vec2i(floor(p)))','bits(floor(p))')
    body = body.replace('.rgb','.rgb()')
    print(body.strip(), '\n};')
    print('void draw(Surface &s, const float *v) {')
    args = []
    i = 0
    for key, ty in fields:
        n = {'vec2f':2,'vec4f':4,'f32':1}[ty]
        args.append(ty+'('+','.join('v[%d]'%j for j in range(i,i+n))+')')
        i += n
    assert i <= 16
    print('    Kernel shader{s.params,{'+','.join(args)+'}};')
    print('    s.draw(shader);\n}\n}')
    kernels.append(name)
assert len(kernels) == 8
print('static const Program programs[] = {')
for name in kernels:
    print('    {' + name+'::source, '+name+'::draw},')
print('};')
