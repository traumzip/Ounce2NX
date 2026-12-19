"""Host checks of the NVN2 mesh and task shader tools: the wrappers (tools/shaders/o2n_mesh.py), the
pack's entry flags (tools/host/o2n_shpack.py, include/o2n/nvn_pack.h) and the extractor's programs
(tools/shaders/o2n_shextract.py). No GPU, no translator, no uam.

    python3 -m unittest discover -s tests -p 'test_mesh_*.py'
"""
from pathlib import Path
import re
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/shaders'))
sys.path.insert(0, str(ROOT / 'tools/host'))
import o2n_mesh as om  # noqa: E402
import o2n_shextract as ox  # noqa: E402
import o2n_shpack as sp  # noqa: E402

HEADER = (ROOT / 'include/o2n/nvn_pack.h').read_text()

# A translated body as the translator writes one: one local size, one shared_memory array, one main.
BODY = '''#version 450
layout (local_size_x = 32, local_size_y = 1, local_size_z = 1) in;
shared uint shared_memory[%d];
void main()
{
    do
    {
        shared_memory[1] = shared_memory[1] + 1u;
    }
    while (shared_memory[1] < 4u);
}
'''


def body_for(size):
    return BODY % ((size + 3) // 4)


def task_info(payload=64, threads=32):
    return {'threads': threads, 'payload': payload, 'ilen': 0, 'lmem': 0}


def mesh_info(verts=3, task=False):
    return {'threads': 32, 'payload': 16 if task else 0, 'isbe': 0, 'task': task, 'verts': verts, 'max_v': 64,
            'max_p': 126, 'vertex': [(None, 0), (None, 1), (None, 2), (None, 3), (1, 0), (1, 1)], 'primitive': [],
            'primitive_system': 0, 'ilen': 0, 'lmem': 0}


def header_int(name):
    return int(re.search(r'#define %s (0x[0-9a-fA-F]+)u' % name, HEADER)[1], 16)


class Wrappers(unittest.TestCase):
    def test_loops_are_bounded(self):
        i = mesh_info()
        g = om.wrap_compute(body_for(om.memory(i)[1]), i)
        self.assertIn('while ((shared_memory[1] < 4u) && ++o2n_iters < %du);' % om.LOOP_MAX, g)
        self.assertEqual(g.count('uint o2n_iters = 0u;'), 1)

    def test_one_main_and_matched_braces(self):
        for i in (mesh_info(), mesh_info(task=True), mesh_info(verts=1)):
            g = om.wrap_compute(body_for(om.memory(i)[1]), i)
            self.assertEqual(len(re.findall(r'^void main\(\)', g, re.M)), 1)
            self.assertEqual(g.count('{'), g.count('}'))
        t = task_info()
        g = om.wrap_task(body_for(om.task_memory(t)[1]), t)
        self.assertEqual(len(re.findall(r'^void main\(\)', g, re.M)), 1)
        self.assertEqual(g.count('{'), g.count('}'))

    def test_too_little_shared_memory_is_refused(self):
        i = mesh_info()
        with self.assertRaises(ValueError):
            om.wrap_compute(body_for(om.memory(i)[1] - 16), i)

    def test_wrapper_bindings_stay_apart(self):
        self.assertEqual(len({om.SB_TPAY, om.SB_TMAP, om.SB_PARAM, om.SB_VTX, om.SB_IDX}), 5)
        # A task shader's SB_TARGS is its own binding, below SB_PARAM (a mesh shader's SB_TMAP is
        # another shader's).
        self.assertEqual(len({om.SB_TPAY, om.SB_TARGS, om.SB_PARAM, om.SB_VTX, om.SB_IDX}), 5)
        self.assertLess(max(om.SB_PARAM, om.SB_VTX, om.SB_IDX), 16)  # the Switch 1's 16 storage buffers


class DummyWorkgroup(unittest.TestCase):
    '''The one mesh workgroup a dispatch of none runs (meshfix_csh.glsl: max(n, 1)).'''
    def setUp(self):
        i = mesh_info(task=True)
        self.glsl = om.wrap_compute(body_for(om.memory(i)[1]), i)
        self.main = self.glsl[self.glsl.rindex('void main()'):]

    def test_skips_the_body_and_writes_only_unused_primitives(self):
        self.assertIn('if (gi >= min(o2n_mp[3], o2n_mp[2]))', self.main)
        dead, live = self.main.split('\n    else\n')
        for gone in ('o2n_mesh_body', 'shared_memory', 'barrier', 'o2n_mv', 'o2n_tmap', 'o2n_tpay'):
            self.assertNotIn(gone, dead)
            if gone != 'o2n_mesh_body':
                self.assertIn(gone, live)
        self.assertIn('for (uint n = lid; n < 378u; n += 32u)', dead)
        self.assertIn('for (uint n = lid; n < 378u; n += 32u)', live)
        self.assertIn('o2n_mi[g * 378u + n] = unused;', dead)
        self.assertEqual(live.count('o2n_mesh_body();'), 1)

    def test_a_mesh_shader_without_a_task_has_no_such_way(self):
        i = mesh_info()
        main = om.wrap_compute(body_for(om.memory(i)[1]), i)
        main = main[main.rindex('void main()'):]
        self.assertNotIn('else', main)


def prim_info(verts=3, max_v=128, max_p=64, prims=((0, 0), (1, 0), (3, 0), (3, 1))):
    i = mesh_info(verts)
    i.update(max_v=max_v, max_p=max_p, vertex=[(None, 0), (None, 1), (None, 2), (None, 3), (2, 0), (2, 1)],
             primitive=list(prims))
    return i


class PerPrimitive(unittest.TestCase):
    """Generic attributes of a primitive, in spare words of the workgroup's vertices."""
    def test_spare_words_hold_every_primitive_once(self):
        for max_v, max_p, npw, spare in ((128, 64, 4, 2), (32, 32, 1, 1), (64, 126, 3, 6), (96, 32, 1, 1)):
            i = prim_info(max_v=max_v, max_p=max_p, prims=[(n, 0) for n in range(3, 3 + npw)])
            self.assertEqual((om.prim_spare(i), om.words_of(i)), (spare, 6 + spare))
            at = om.prim_word(i, 'g', 'k').replace('u', '').replace('/', '//')
            for g in (0, 3):
                seen = [eval(at, {'g': g, 'k': k}) for k in range(max_p * npw)]
                self.assertEqual(len(set(seen)), max_p * npw)
                for a in seen:
                    self.assertTrue(g * max_v * (6 + spare) <= a < (g + 1) * max_v * (6 + spare))
                    self.assertGreaterEqual(a % (6 + spare), 6)  # never one of the vertex's own words

    def test_without_them_nothing_changes(self):
        i = mesh_info()
        self.assertEqual((om.prim_spare(i), om.words_of(i)), (0, 6))
        self.assertEqual(om.memory(i)[0][3] - om.memory(i)[0][2], 2 * 6 * 32 * 4)
        glsl = om.wrap_compute(body_for(om.memory(i)[1]), i)
        self.assertNotIn('per-primitive', glsl)
        self.assertNotIn('uint p =', om.vertex_shader(i))

    def test_stage_memory_has_their_blocks_after_the_vertices(self):
        i = prim_info()
        lay = om.memory(i)[0]
        self.assertEqual(lay[3] - lay[2], (4 * 6 + 2 * 4) * 32 * 4)  # 128 vertices of 6 words, 64 primitives of 4
        glsl = om.wrap_compute(body_for(om.memory(i)[1]), i)
        self.assertIn('uint b = %du + (p >> 5) * 128u + (p & 31u);' % (lay[2] // 4 + 4 * 6 * 32), glsl)
        self.assertIn('uint b = %du + (v >> 5) * 192u + (v & 31u);' % (lay[2] // 4), glsl)
        self.assertEqual(glsl.count('{'), glsl.count('}'))

    def test_vertex_shader_takes_the_primitive_from_the_vertex_number(self):
        i = prim_info()
        vs = om.vertex_shader(i)
        self.assertIn('uint p = uint(gl_VertexID) / 3u;', vs)
        for n, c in i['primitive']:
            k = i['primitive'].index((n, c))
            self.assertIn('o2n_mv[%s]' % om.prim_word(i, 'pg', 'pk + %du' % k), re.search('o2n_a%d = .*' % n, vs)[0])
        self.assertIn('o2n_a2 = vec4(uintBitsToFloat(o2n_mv[b + 4u]), uintBitsToFloat(o2n_mv[b + 5u]), 0.0, 1.0);', vs)

    def control(self, omap=(), system=0, isbe=0):
        """A control section and code area: 3 vertices a primitive, a position and attribute 2.xy."""
        ctl = bytearray(0x80)
        ctl[0x56], ctl[0x5f], ctl[0x68] = 7, 3, 0x80
        struct.pack_into('<3H', ctl, 0x58, 32, 0, isbe)
        struct.pack_into('<3I', ctl, 0x60, 128 | 64 << 16, 0x100, 0x80)
        struct.pack_into('<I', ctl, 0x38, 0x100)
        area = bytearray(0x180)
        area[0x35], area[0x37] = 0xf0, 0x03
        for n, c in omap:
            area[0x136 + n // 2] |= 1 << (4 * (n % 2) + c)
        area[0x135] |= system
        return bytes(ctl), bytes(area)

    def test_mesh_info_takes_generic_ones_only(self):
        i, why = om.mesh_info(*self.control([(0, 0), (1, 0), (3, 0), (3, 1)]))
        self.assertIsNone(why)
        self.assertEqual(i['primitive'], [(0, 0), (1, 0), (3, 0), (3, 1)])
        self.assertEqual(om.words_of(i), 8)
        for control, reason in ((self.control([(0, 0)], system=1), 'system values'),
                                (self.control([(0, 0)], system=0x10), 'system values'),
                                (self.control([(2, 2)]), 'both'),
                                (self.control([(0, 0)], isbe=16), 'records')):
            self.assertIn(reason, om.mesh_info(*control)[1])


class Indexed(unittest.TestCase):
    """gpu_mesh_indexed: mesh parameter 7 bit 0 and the indexed pass-through vertex shader."""
    def test_unused_primitives_follow_the_switch(self):
        i = mesh_info(task=True)
        g = om.wrap_compute(body_for(om.memory(i)[1]), i)
        self.assertEqual(g.count('uint unused = (o2n_mp[7] & 1u) != 0u ? g * 64u : 0xffffffffu;'), 2)
        self.assertNotIn('= 0xffffffffu;', g.replace('? g * 64u : 0xffffffffu;', ''))
        # Points and lines keep 0xffffffff: the indexed draw takes triangles only.
        i = mesh_info(verts=1)
        self.assertIn('uint unused = 0xffffffffu;', om.wrap_compute(body_for(om.memory(i)[1]), i))

    def test_indexed_vertex_shader(self):
        i = mesh_info()
        vs = om.vertex_shader(i, indexed=True)
        self.assertIn('uint b = uint(gl_VertexID) * 6u;', vs)
        self.assertNotIn('o2n_mi', vs)
        self.assertEqual(vs.count('{'), vs.count('}'))
        self.assertIn('o2n_mi[gl_VertexID]', om.vertex_shader(i))
        for bad in (mesh_info(verts=2), prim_info()):
            with self.assertRaises(ValueError):
                om.vertex_shader(bad, indexed=True)

    def test_key_matches_the_runtime(self):
        xor = int(re.search(r'O2N_PACK_MESH_VSI_XOR (0x[0-9a-f]+)ull', HEADER)[1], 16)
        self.assertEqual(xor, om.MESH_VSI_XOR)
        self.assertNotEqual(om.MESH_VSI_XOR, om.MESH_VS_XOR)
        self.assertEqual(om.vsi_key('0123456789abcdef'), '%016x' % (0x0123456789abcdef ^ xor))


class PackFormat(unittest.TestCase):
    def test_flags_and_key_match_the_runtime(self):
        self.assertEqual(sp.PACK_MESH, header_int('O2N_PACK_MESH'))
        self.assertEqual(sp.PACK_TASK, header_int('O2N_PACK_TASK'))
        self.assertEqual(sp.PACK_GS_PASSTHROUGH, header_int('O2N_PACK_GS_PASSTHROUGH'))
        xor = int(re.search(r'O2N_PACK_MESH_VS_XOR (0x[0-9a-f]+)ull', HEADER)[1], 16)
        self.assertEqual(xor, om.MESH_VS_XOR)
        self.assertEqual(om.vs_key('0123456789abcdef'), '%016x' % (0x0123456789abcdef ^ xor))
        self.assertIn('uint8_t mesh_words;', HEADER)

    def test_other_entries_are_as_before(self):
        # The header's last byte stays 0: an entry is byte for byte what struct "<7Bx" wrote.
        meta = {'stage': 'ps', 'cbufs': [{'binding': 1, 'slot': 3}], 'sbufs': [], 'textures': [], 'images': []}
        e, _s, _d = sp.entry(meta, b'')
        self.assertEqual(e[:8], struct.pack('<7Bx', sp.DK_STAGE['ps'], 1, 0, 0, 0, 0, 0))
        e, _s, _d = sp.entry(dict(meta, gs_passthrough=True, stage='gs'), b'')
        self.assertEqual(e[5], sp.PACK_GS_PASSTHROUGH)
        self.assertEqual(e[7], 0)

    def test_mesh_and_task_entries(self):
        meta = {'stage': 'cs', 'cbufs': [], 'sbufs': [], 'textures': [], 'images': []}
        e, _s, _d = sp.entry(dict(meta, mesh=True, mesh_words=9), b'')
        self.assertEqual((e[0], e[5], e[7]), (sp.DK_STAGE['cs'], sp.PACK_MESH, 9))
        e, _s, _d = sp.entry(dict(meta, task=True), b'')
        self.assertEqual((e[5], e[7]), (sp.PACK_TASK, 0))
        with self.assertRaises(ValueError):
            sp.entry(dict(meta, mesh=True, mesh_words=0), b'')


class RuntimeMatches(unittest.TestCase):
    """The runtime's mesh draw (src/runtime/nvn_dk.c mesh_draw) binds the wrappers' buffers where they read them."""
    def test_bindings(self):
        src = (ROOT / 'src/runtime/nvn_dk.c').read_text()
        got = {n: int(v) for n, v in re.findall(r'#define MESH_SB_(\w+) (\d+)u', src)}
        self.assertEqual(got, {'PARAM': om.SB_PARAM, 'VTX': om.SB_VTX, 'IDX': om.SB_IDX, 'TPAY': om.SB_TPAY,
                               'TARGS': om.SB_TARGS})
        self.assertEqual(om.SB_TMAP, om.SB_TPAY + 1)  # bound with SB_TPAY in one call

    def test_task_words(self):
        # The task wrapper reserves mesh workgroups at word 12 of its parameters, which meshfix reads
        # as a {count, first} record at +48 (first: word 13, left 0).
        t = task_info()
        g = om.wrap_task(body_for(om.task_memory(t)[1]), t)
        self.assertIn('atomicAdd(o2n_tp[12], n)', g)
        self.assertIn('meshfix_run(cb, tpar + 48, par);', (ROOT / 'src/runtime/nvn_dk.c').read_text())


class TaskArgs(unittest.TestCase):
    """gpu_mesh_task_args: the task wrapper writes meshfix's words when task parameter 1 is set."""
    def setUp(self):
        t = task_info()
        self.glsl = om.wrap_task(body_for(om.task_memory(t)[1]), t)
        self.fix = (ROOT / 'src/runtime/shaders/meshfix_csh.glsl').read_text()

    def test_every_workgroup_reaches_the_count(self):
        main = self.glsl[self.glsl.rindex('void main()'):]
        self.assertNotIn('return;', main)
        self.assertIn('if (o2n_tp[1] != 0u && lid == 0u)', main)
        self.assertIn('atomicAdd(o2n_tp[7], 1u) + 1u == max(o2n_tp[4], 1u)', main)
        self.assertEqual(main.count('{'), main.count('}'))

    def test_same_words_as_meshfix(self):
        fixed = set(int(w) for w in re.findall(r'par\[(\d+)\] =', self.fix))
        written = set(int(w) for w in re.findall(r'o2n_ta\[(\d+)\] =', self.glsl))
        self.assertEqual(fixed - written, set())
        self.assertEqual(written - fixed, {12})  # the vertex offset of an indexed draw, 0

    def test_runtime_binds_it(self):
        src = (ROOT / 'src/runtime/nvn_dk.c').read_text()
        self.assertEqual(int(re.search(r'#define MESH_SB_TARGS (\d+)u', src)[1]), om.SB_TARGS)


class ExtractPrograms(unittest.TestCase):
    def found(self, *taken):
        f = ox.Found('/nonexistent')
        f.program(list(taken))
        return f.programs

    def test_a_mesh_program_is_task_mesh_pixel(self):
        self.assertEqual(self.found(('ts', 'a'), ('ms', 'b'), ('ps', 'c')), {('a', 'b', 'c')})
        self.assertEqual(self.found(('ms', 'b')), {('-', 'b', '-')})

    def test_graphics_programs_are_as_before(self):
        self.assertEqual(self.found(('vs', 'a'), ('ps', 'c'), ('cs', 'x')), {('a', '-', '-', '-', 'c')})
        self.assertEqual(self.found(('ts', 'a'), ('ps', 'c')), set())  # one stage left: no program
        self.assertEqual(ox.TAKEN, set(ox.STAGES) | {'ts', 'ms'})


if __name__ == '__main__':
    unittest.main()
