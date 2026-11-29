#!/usr/bin/env python3
"""Reproduce the audited native AO GLSL from its original instruction graph.

This intentionally accepts only the sealed shader pair and specialization
state, not arbitrary SPIR-V. Unsupported operations fail, never approximate.
Requires spirv-dis.
"""
import argparse
from dataclasses import dataclass
import hashlib
from pathlib import Path
import re
import shlex
import struct
import subprocess
import tempfile

@dataclass(frozen=True)
class Expr:
    kind: str
    args: tuple
    size: int = 1

def expr(kind, *args, size=1):
    return Expr(kind, args, size)

def text(value):
    k, a, n = value.kind, value.args, value.size
    if k == 'name':
        return a[0]
    if k == 'constant':
        def number(x):
            if isinstance(x, bool):
                return 'true' if x else 'false'
            return repr(x) if isinstance(x, float) else str(x)
        return number(a[0]) if n == 1 else f'vec{n}(' + ', '.join(map(number, a)) + ')'
    if k == 'swizzle':
        return '(' + text(a[0]) + ').' + ''.join('xyzw'[i] for i in a[1:])
    if k == 'construct':
        return f'vec{n}(' + ', '.join(map(text, a)) + ')'
    if k == 'insert':
        item, parent, index = a
        return f'vec{n}(' + ', '.join(text(item) if i == index else
                text(expr('swizzle', parent, i)) for i in range(n)) + ')'
    if k == 'select':
        return f'({text(a[0])} ? {text(a[1])} : {text(a[2])})' if n == 1 else \
            f'mix({text(a[2])}, {text(a[1])}, {text(a[0])})'
    if k == 'eq':
        return f'({text(a[0])} == {text(a[1])})' if n == 1 else \
            f'equal({text(a[0])}, {text(a[1])})'
    if k == 'ge':
        return f'({text(a[0])} >= {text(a[1])})' if n == 1 else \
            f'greaterThanEqual({text(a[0])}, {text(a[1])})'
    if k == 'lt':
        return f'({text(a[0])} < {text(a[1])})' if n == 1 else \
            f'lessThan({text(a[0])}, {text(a[1])})'
    if k in ('add', 'mul', 'div'):
        return '(' + text(a[0]) + {'add': ' + ', 'mul': ' * ', 'div': ' / '}[k] + text(a[1]) + ')'
    if k == 'negate':
        return '(-' + text(a[0]) + ')'
    if k == 'sample':
        return f'texture({a[0]}, ({text(a[1])}).xy)'
    return k + '(' + ', '.join(map(text, a)) + ')'

def decompile(source, state, target, mode, *, vertex_outputs=None, lower_operation=None,
              input_vectors=None, sampler_names=None, preamble_override=None, vertex_epilogue=None,
              specialization_values=None):
    assembly = subprocess.check_output(['spirv-dis', '--raw-id', str(source)], text=True)
    (target.with_suffix('.spvasm')).write_text(assembly)
    instructions = []
    for line in assembly.splitlines():
        tokens = shlex.split(line)
        if not tokens or tokens[0].startswith(';'):
            continue
        ident = None
        if len(tokens) > 1 and tokens[1] == '=':
            ident, tokens = tokens[0], tokens[2:]
        instructions.append((ident, tokens[0], tokens[1:]))
    values, names, types, variables, labels, spec_ids = {}, {}, {}, {}, {}, {}
    for index, (ident, op, a) in enumerate(instructions):
        if op == 'OpName':
            names[a[0]] = a[1]
        elif op == 'OpDecorate' and a[1] == 'SpecId':
            spec_ids[a[0]] = int(a[2])
        elif op == 'OpLabel':
            labels[ident] = index
        elif op.startswith('OpType'):
            types[ident] = (op, a)
    def size(type_):
        op, a = types[type_]
        return int(a[1]) if op == 'OpTypeVector' else 1
    for ident, op, a in instructions:
        if op in ('OpConstant', 'OpSpecConstant'):
            value = float(a[1]) if types[a[0]][0] == 'OpTypeFloat' else int(a[1])
            if op == 'OpSpecConstant' and specialization_values is not None:
                value = specialization_values[spec_ids[ident]]
            values[ident] = expr('constant', value)
        elif op == 'OpConstantComposite':
            values[ident] = expr('constant', *(x for i in a[1:] for x in values[i].args), size=size(a[0]))
        elif op == 'OpConstantNull':
            values[ident] = expr('constant', *([0.0] * size(a[0])), size=size(a[0]))
        elif op == 'OpVariable':
            name = names.get(ident, ident)
            values[ident] = ('pointer', name)
            if len(a) == 3:
                variables[name] = values[a[2]]
    words = struct.unpack('<' + 'I' * (len(state) // 4), state)
    output, audit, versions = [], [], {}
    start = next(i for i, (ident, op, a) in enumerate(instructions)
                 if op == 'OpFunction' and names.get(ident) == ('vs_main' if mode == 'vertex' else 'ps_main'))
    cursor = start + 1
    steps = 0
    while True:
        ident, op, a = instructions[cursor]
        cursor += 1
        steps += 1
        assert steps < 10000
        if op == 'OpReturn':
            break
        if op in ('OpLabel', 'OpSelectionMerge'):
            continue
        if op == 'OpBranch':
            cursor = labels[a[0]]
            continue
        if op == 'OpBranchConditional':
            cond = values[a[0]]
            if cond.kind != 'constant':
                branch = instructions[labels[a[1]]:labels[a[1]] + 3]
                assert branch[1][1:] == ('OpDemoteToHelperInvocation', []), branch
                assert branch[2][1:] == ('OpBranch', [a[2]]), branch
                output.append('    if (' + text(cond) + ') demote;')
                cursor = labels[a[2]]
                continue
            assert cond.size == 1, (op, a, cond)
            cursor = labels[a[1] if cond.args[0] else a[2]]
            audit.append(dict(instruction=cursor, selected_condition=bool(cond.args[0])))
            continue
        n = size(a[0]) if ident and a[0] in types else 1
        if op == 'OpAccessChain':
            base = values[a[1]]
            assert isinstance(base, tuple) and base[0] == 'pointer'
            indices = [int(values[i].args[0]) for i in a[2:]]
            values[ident] = ('pointer', base[1], *indices)
        elif op == 'OpLoad':
            pointer = values[a[1]]
            assert pointer[0] == 'pointer', pointer
            _, base, *indices = pointer
            if base == 'cF':
                assert mode == 'vertex' and indices[0] == 0
                values[ident] = expr('name', f'nativeVertex[{indices[1]}]', size=4)
            elif base == 'o':
                assert mode == 'vertex' and len(indices) == 1
                values[ident] = variables.get('o' + str(indices[0]), expr('constant', 0.0, 0.0, 0.0, 0.0, size=4))
            elif base == 'c':
                assert indices[0] == 1
                values[ident] = expr('name', f'nativePixel[{indices[1]}]', size=4)
            elif base == 'spec_state':
                values[ident] = expr('constant', words[indices[0]])
            elif base == 'render_state':
                values[ident] = expr('constant', 0)
            elif base == 'v' and mode == 'vertex':
                assert indices[0] in (0, 1)
                values[ident] = expr('name', input_vectors[indices[0]] if input_vectors is not None else
                                    'vec4(position, 1.0)' if indices[0] == 0 else 'vec4(texcoord, 0.0, 1.0)', size=4)
            elif base == 'v':
                if input_vectors is not None:
                    values[ident] = expr('name', input_vectors[indices[0]], size=4)
                else:
                    var = (('depthCoord', 2), ('randomCoord', 2), ('depthScale', 3), ('depthTranslation', 3))[indices[0]]
                    values[ident] = expr('name', 'vec4(' + var[0] + (', 0.0, 0.0)' if var[1] == 2 else ', 0.0)'), size=4)
            elif base.startswith('t') and base.endswith('_2d'):
                values[ident] = ('image', int(base[1]))
            elif base == 'sampler_heap':
                values[ident] = ('sampler',)
            else:
                assert not indices
                values[ident] = variables[base]
        elif op == 'OpSampledImage':
            values[ident] = values[a[1]]
        elif op == 'OpImageSampleImplicitLod':
            assert len(a) == 3
            unit = values[a[1]][1]
            sampler = ('depthMap', 'normalMap', 'randomMap')[unit] if mode == 'occlusion' else ('colorMap', 'depthMap')[unit]
            if sampler_names is not None:
                sampler = sampler_names[unit]
            values[ident] = expr('sample', sampler, values[a[2]], size=4)
        elif op == 'OpImageGather':
            values[ident] = expr('name', 'UNSUPPORTED_FETCH4_PATH', size=4)
        elif op == 'OpImage':
            values[ident] = values[a[1]]
        elif op == 'OpImageQuerySizeLod':
            # Fetch4 is disabled in these captures, so queried dimensions are dead.
            values[ident] = expr('constant', 1280, 960, size=2)
        elif op in ('OpConvertSToF', 'OpConvertUToF'):
            v = values[a[1]]
            assert v.kind == 'constant'
            values[ident] = expr('constant', *map(float, v.args), size=n)
        elif op == 'OpCompositeExtract':
            v, component = values[a[1]], int(a[2])
            if v.kind == 'constant':
                values[ident] = expr('constant', v.args[component])
            else:
                values[ident] = expr('swizzle', v, component)
        elif op == 'OpVectorShuffle':
            v, w = values[a[1]], values[a[2]]
            indices = list(map(int, a[3:]))
            if v == w:
                indices = [i % v.size for i in indices]
            if v.kind == w.kind == 'constant':
                values[ident] = expr('constant', *((v.args + w.args)[i] for i in indices), size=n)
            elif all(i < v.size for i in indices):
                values[ident] = expr('swizzle', v, *indices, size=n)
            else:
                values[ident] = expr('construct', *(expr('swizzle', v if i < v.size else w,
                                    i if i < v.size else i - v.size) for i in indices), size=n)
        elif op == 'OpCompositeConstruct':
            parts = [values[i] for i in a[1:]]
            if all(p.kind == 'constant' for p in parts):
                values[ident] = expr('constant', *(x for p in parts for x in p.args), size=n)
            else:
                values[ident] = expr('construct', *parts, size=n)
        elif op == 'OpCompositeInsert':
            values[ident] = expr('insert', values[a[1]], values[a[2]], int(a[3]), size=n)
        elif op == 'OpSelect':
            c, yes, no = (values[i] for i in a[1:])
            if c.kind == 'constant':
                assert all(x == c.args[0] for x in c.args)
                values[ident] = yes if c.args[0] else no
            else:
                values[ident] = expr('select', c, yes, no, size=n)
        elif op in ('OpIMul', 'OpIAdd', 'OpISub'):
            v, w = (values[i] for i in a[1:])
            assert v.kind == w.kind == 'constant'
            f = {'OpIMul': lambda x, y: x * y, 'OpIAdd': lambda x, y: x + y,
                 'OpISub': lambda x, y: x - y}[op]
            values[ident] = expr('constant', *(f(x, y) for x, y in zip(v.args, w.args)), size=n)
        elif op in ('OpIEqual', 'OpINotEqual', 'OpBitFieldUExtract'):
            operands = [values[i] for i in a[1:]]
            assert all(x.kind == 'constant' and x.size == 1 for x in operands)
            v = [x.args[0] for x in operands]
            result = v[0] == v[1] if op == 'OpIEqual' else v[0] != v[1] if op == 'OpINotEqual' else (v[0] >> v[1]) & ((1 << v[2]) - 1)
            values[ident] = expr('constant', result)
        elif op in ('OpFAdd', 'OpFMul', 'OpVectorTimesScalar', 'OpFDiv', 'OpFNegate', 'OpFOrdEqual', 'OpFOrdGreaterThanEqual', 'OpFOrdLessThan', 'OpDPdx', 'OpDPdy', 'OpAny'):
            kind = {'OpFAdd': 'add', 'OpFMul': 'mul', 'OpFDiv': 'div', 'OpFNegate': 'negate',
                    'OpVectorTimesScalar': 'mul', 'OpFOrdEqual': 'eq', 'OpFOrdGreaterThanEqual': 'ge',
                    'OpDPdx': 'dFdx', 'OpDPdy': 'dFdy', 'OpFOrdLessThan': 'lt', 'OpAny': 'any'}[op]
            values[ident] = expr(kind, *(values[i] for i in a[1:]), size=n)
        elif op == 'OpExtInst':
            func = {'FMax': 'max', 'FAbs': 'abs', 'Log2': 'log2', 'Exp2': 'exp2',
                    'FClamp': 'clamp', 'NClamp': 'clamp', 'InverseSqrt': 'inversesqrt'}[a[2]]
            values[ident] = expr(func, *(values[i] for i in a[3:]), size=n)
        elif op == 'OpStore':
            pointer, value = values[a[0]], values[a[1]]
            if pointer[1] == 'o':
                assert mode == 'vertex' and len(pointer) == 3
                base = 'o' + str(pointer[2])
            else:
                assert len(pointer) == 2
                base = pointer[1]
            versions[base] = versions.get(base, 0) + 1
            name = base + '_' + str(versions[base])
            output.append('    vec4 ' + name + ' = ' + text(value) + ';')
            variables[base] = expr('name', name, size=4)
        else:
            raise AssertionError((op, a))
        value = values.get(ident)
        if op in ('OpFAdd', 'OpFMul', 'OpVectorTimesScalar', 'OpFDiv', 'OpFNegate', 'OpExtInst', 'OpDPdx', 'OpDPdy', 'OpImageSampleImplicitLod'):
            if lower_operation is not None:
                value = lower_operation(ident, value)
            type_op, type_args = types[a[0]]
            scalar = types[type_args[0]][0] if type_op == 'OpTypeVector' else type_op
            assert scalar in ('OpTypeFloat', 'OpTypeBool'), (op, scalar)
            type_name = ('bool' if n == 1 else 'bvec' + str(n)) if scalar == 'OpTypeBool' else ('float' if n == 1 else 'vec' + str(n))
            name = 'ssa_' + ident[1:]
            output.append('    ' + type_name + ' ' + name + ' = ' + text(value) + ';')
            values[ident] = expr('name', name, size=n)
    preamble = '''#version 330 core
#extension GL_ARB_gpu_shader5 : require
uniform sampler2D depthMap;
uniform sampler2D normalMap;
uniform sampler2D randomMap;
uniform sampler2D colorMap;
uniform vec4 nativePixel[12];
in vec2 depthCoord;
'''
    if mode == 'occlusion':
        preamble += 'in vec2 randomCoord;\nin vec3 depthScale;\nin vec3 depthTranslation;\n'
    preamble += 'out vec4 fragColor;\n'
    if mode == 'vertex':
        preamble = '#version 330 core\n#extension GL_ARB_gpu_shader5 : require\nlayout(location=0) in vec3 position;\nlayout(location=1) in vec2 texcoord;\nuniform vec4 nativeVertex[16];\nout vec2 depthCoord;\nout vec2 randomCoord;\nout vec3 depthScale;\nout vec3 depthTranslation;\n'
        if vertex_outputs is None:
            vertex_outputs = [('gl_Position', 0, ''), ('depthCoord', 1, '.xy'), ('randomCoord', 2, '.xy'), ('depthScale', 3, '.xyz'), ('depthTranslation', 4, '.xyz')]
        for name, index, swizzle in vertex_outputs:
            output.append('    ' + name + ' = ' + text(variables[index if isinstance(index, str) else 'o' + str(index)]) + swizzle + ';')
        output.extend(vertex_epilogue if vertex_epilogue is not None else [
            '    gl_Position.y = -gl_Position.y;',
            '    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;'])
    else:
        output.append('    fragColor = ' + text(variables['oC0']) + ';')
    preamble = preamble_override if preamble_override is not None else preamble
    if mode == 'vertex':
        positions = {a[0] for _, op, a in instructions
                     if op == 'OpDecorate' and a[1:] == ['BuiltIn', 'Position']}
        invariant = {a[0] for _, op, a in instructions
                     if op == 'OpDecorate' and a[1:] == ['Invariant']}
        if positions & invariant and 'invariant gl_Position;' not in preamble:
            preamble += 'invariant gl_Position;\n'
    target.write_text(preamble + 'void main() {\n' + '\n'.join(output) + '\n}\n')
    assert 'UNSUPPORTED_FETCH4_PATH' not in target.read_text()
    return dict(source=str(source), statements=len(output), selected_branches=audit,
                specialization_words=list(words))

def remove_dead_statements(target, extra_roots=()):
    # Remove unreachable pure computations, including the disabled Fetch4
    # coordinate path. No live arithmetic is reassociated or constrained.
    lines = target.read_text().splitlines()
    declarations = {}
    for i, line in enumerate(lines):
        match = re.fullmatch(r'    (?:float|vec[234]|bool|bvec[234]) (\w+) = (.*);', line)
        if match:
            declarations[match[1]] = (i, match[2])
    roots = [line for line in lines if re.match(r'    (?:fragColor|gl_Position|depthCoord|randomCoord|depthScale|depthTranslation)(?:\.[xyzw])? =', line)]
    roots += [line for line in lines if any(line.startswith(prefix) for prefix in extra_roots)]
    reachable = set()
    def visit(expression):
        for token in re.findall(r'\b[a-zA-Z_]\w*\b', expression):
            if token in declarations and token not in reachable:
                reachable.add(token)
                visit(declarations[token][1])
    for root in roots:
        visit(root)
    removed = {i for name, (i, _) in declarations.items() if name not in reachable}
    target.write_text('\n'.join(line for i, line in enumerate(lines) if i not in removed)+'\n')


HEADER = "#pragma once\n\n#include \"native_deferred_occlusion_arithmetic.h\"\n\n#include <string>\n\nnamespace foreverviewer {\n\n// Generated from the installed OccZCmp shader's audited instruction graph.\n// ssa_N names retain native SPIR-V result IDs. Keep each arithmetic temporary:\n// recursively folding the graph changes legal multiply-add contraction.\n// The default graph is unchanged; the explicit device variant preserves\n// recovered projection/export rounding, without fitted coefficients.\n// Callers own activation, prepass inputs, native constants/samplers and the\n// alpha-only write mask preserving the deferred target's existing shadow RGB.\n// This component does not enable the incomplete deferred renderer pipeline.\n"

def native_projection_variant(source):
    pattern = r'    vec4 (ssa_\d+) = \(mix\((r\d+_\d+),[^\n]+equal\(\(nativePixel\[9\]\)\.xyzz,[^\n]+\n    vec4 (ssa_\d+) = \(\1 \+ (r\d+_\d+)\);'
    sites = list(re.finditer(pattern, source))
    expected = [499, 791, 1071, 1351, 1631, 1911, 2191, 2450,
        2700, 2910, 3158, 3368, 3616, 3796, 4112, 4243]
    assert [int(match[3].removeprefix('ssa_')) for match in sites] == expected
    for match in sites:
        product, point, output, translation = match.groups()
        old = '    vec4 ' + output + ' = (' + product + ' + ' + translation + ');'
        new = '#ifdef FV_NATIVE_OCCLUSION_ARITHMETIC\n    vec4 ' + output + \
            ' = nativeOcclusionProjection(' + point + ', nativePixel[9].xyz, nativePixel[10].xyz);\n#else\n' + old + '\n#endif'
        assert source.count(old) == 1
        source = source.replace(old, new)
    assert source.count('    fragColor = oC0_1;') == 1
    return source.replace('    fragColor = oC0_1;', '    fragColor = oC0_1;\n'
        '#ifdef FV_NATIVE_OCCLUSION_ARITHMETIC\n    fragColor.a = nativeOcclusionAlphaRtz(r0_40.w);\n#endif')

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--vertex-spv', type=Path, required=True)
    parser.add_argument('--fragment-spv', type=Path, required=True)
    parser.add_argument('--specialization-state', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    for path, expected in (
        (args.vertex_spv, '41fbfc65b3b7fbdc0cd0921407fd1883eecb004073dac878a57ed3b9bf5266e3'),
        (args.fragment_spv, '0cbb9809d4a8b1ad50d8b01df7d34a2b8592d5459a3a200a9d7c2340e9642dfb'),
        (args.specialization_state, 'ee882e1268bdfc8b230979de7fb0d4ac1be3628b78120300212c0f407141ebc0')):
        if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise ValueError('Unaudited input: ' + str(path))
    output = HEADER
    with tempfile.TemporaryDirectory(prefix='native-ao-') as temporary:
        for mode, path, function in (
            ('vertex', args.vertex_spv, 'NativeDeferredOcclusionVertexShader'),
            ('occlusion', args.fragment_spv, 'NativeDeferredOcclusionFragmentShader')):
            target = Path(temporary) / (mode + '.glsl')
            decompile(path, args.specialization_state.read_bytes(), target, mode)
            remove_dead_statements(target)
            text = target.read_text().replace('uniform sampler2D colorMap;\n', '')
            if mode == 'vertex':
                output += '\ninline std::string ' + function + '() {\n    return R"glsl(' + text + ')glsl";\n}\n'
            else:
                preamble = '#version 330 core\n#extension GL_ARB_gpu_shader5 : require\n'
                assert text.startswith(preamble)
                body = native_projection_variant(text.removeprefix(preamble))
                output += '\ninline std::string ' + function + 'ForDevice(NativeDeferredOcclusionArithmetic arithmetic) {\n'
                output += '    std::string prefix = "#version 330 core\\n#extension GL_ARB_gpu_shader5 : require\\n";\n'
                output += '    if (arithmetic == NativeDeferredOcclusionArithmetic::FusedProjectionRtzExport)\n'
                output += '        prefix += NativeDeferredOcclusionArithmeticShader();\n'
                output += '    return prefix + R"glsl(' + body + ')glsl";\n}\n'
                output += '\ninline std::string ' + function + '() {\n    return ' + function + \
                    'ForDevice(NativeDeferredOcclusionArithmetic::ShaderDefined);\n}\n'
    output += '\n} // namespace foreverviewer\n'
    args.output.write_text(output)


if __name__ == '__main__':
    main()
