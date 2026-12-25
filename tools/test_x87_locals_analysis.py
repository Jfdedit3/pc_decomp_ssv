"""Tests for the conservative decoded-block depth proof, not the acceptance harness."""
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace

from third_party import prepared
sys.path.insert(0, str(prepared('pcrecomp')))
from tools.disasm.disasm32 import BasicBlock, Function, Instruction
from x87_locals_analysis import Rejected, analyze
from x87_locals_lower import lower


def ins(address, op, *, mem=False, target=None):
    operand = ([SimpleNamespace(type=3, size=4)] if mem else
               [SimpleNamespace(type=2, imm=target)] if target is not None else None)
    return Instruction(address, 1, op, '', b'\x90', operand)


def block(address, instructions, successors=()):
    return BasicBlock(address, instructions[-1].end_address, instructions, list(successors))


class DepthTests(unittest.TestCase):
    def test_balanced(self):
        f = Function(1, blocks={1: block(1, [ins(1, 'fld', mem=True),
                                               ins(2, 'fstp', mem=True), ins(3, 'ret')])})
        proof = analyze(f)
        self.assertEqual(proof.before, {1: 0, 2: 1, 3: 0})
        self.assertEqual(proof.returns, frozenset({0}))

    def test_join_mismatch(self):
        f = Function(1, blocks={
            1: block(1, [ins(1, 'je', target=4)], [2, 4]),
            2: block(2, [ins(2, 'fld', mem=True), ins(3, 'jmp', target=5)], [5]),
            4: block(4, [ins(4, 'nop')], [5]),
            5: block(5, [ins(5, 'ret')]),
        })
        with self.assertRaisesRegex(Rejected, 'depth mismatch'):
            analyze(f)

    def test_unknown_transfer_and_overlapping_entry(self):
        f = Function(1, blocks={1: block(1, [ins(1, 'jmp')])})
        with self.assertRaisesRegex(Rejected, 'indirect transfer'):
            analyze(f)
        f = Function(1, blocks={1: block(1, [ins(1, 'nop'), ins(2, 'ret')])})
        self.assertEqual(analyze(f, other_entries={2}).returns, frozenset({0}))

    def test_underflow(self):
        f = Function(1, blocks={1: block(1, [ins(1, 'fstp', mem=True), ins(2, 'ret')])})
        with self.assertRaisesRegex(Rejected, 'underflow'):
            analyze(f)

    def test_missing_conditional_arm(self):
        f = Function(1, blocks={1: block(1, [ins(1, 'je', target=4)], [2]),
                                2: block(2, [ins(2, 'ret')])})
        with self.assertRaisesRegex(Rejected, 'incomplete'):
            analyze(f)

    def test_balanced_backedge_reaches_fixed_point(self):
        f = Function(1, blocks={
            1: block(1, [ins(1, 'fld', mem=True), ins(2, 'fstp', mem=True),
                         ins(3, 'je', target=1)], [1, 4]),
            4: block(4, [ins(4, 'ret')]),
        })
        self.assertEqual(analyze(f).returns, frozenset({0}))

    def test_backedge_with_depth_mismatch_is_rejected(self):
        f = Function(1, blocks={
            1: block(1, [ins(1, 'fld', mem=True), ins(2, 'je', target=1)], [1, 3]),
            3: block(3, [ins(3, 'fstp', mem=True), ins(4, 'ret')]),
        })
        with self.assertRaisesRegex(Rejected, 'depth mismatch at join'):
            analyze(f)

    def test_lower_keeps_load_and_store_order(self):
        f = Function(1, blocks={1: block(1, [ins(1, 'fld', mem=True),
                                               ins(2, 'fstp', mem=True), ins(3, 'ret')])})
        body = ('void test(void) {\n    RECOMP_REGS_LOCALS\n'
                '    fp_push(*(float*)&MEM32(ecx)); /* 0x00000001: fld dword ptr [ecx] */\n'
                '    { float _v = (float)fp_pop(); *(float*)ADDR(eax) = _v; } /* 0x00000002: fstp dword ptr [eax] */\n'
                '    return;\n}\n')
        result, _ = lower(f, body, other_entries=set())
        self.assertIn('_x87_local_0 = (double)(*(float*)&MEM32(ecx)); lift32_clear_c1();', result)
        self.assertIn('(float)_x87_local_0', result)
        self.assertNotIn('fp_pop()', result)

    def test_memory_arithmetic_preserves_control_expression(self):
        f = Function(1, blocks={1: block(1, [ins(1, 'fld', mem=True), ins(2, 'fsub', mem=True),
                                               ins(3, 'fstp', mem=True), ins(4, 'ret')])})
        body = ('void test(void) {\n    RECOMP_REGS_LOCALS\n'
                '    fp_push(*(float*)&MEM32(ecx)); /* 0x00000001: fld dword ptr [ecx] */\n'
                '    { g_st_i64[0] = 0; /* invalidate FILD shadow */ _st[0] -= (double)*(float*)ADDR(eax); /* 0x00000002: fsub dword ptr [eax] */ }\n'
                '    { float _v = (float)fp_pop(); *(float*)ADDR(eax) = _v; } /* 0x00000003: fstp dword ptr [eax] */\n'
                '    return;\n}\n')
        result, _ = lower(f, body, other_entries=set())
        self.assertIn('_x87_local_0 -= (double)*(float*)ADDR(eax);', result)
        self.assertNotIn('g_st_i64[0]', result)

    def test_compare_and_status(self):
        f = Function(1, blocks={1: block(1, [ins(1, 'fld', mem=True), ins(2, 'ftst'),
                                               ins(3, 'fstp', mem=True), ins(4, 'ret')])})
        body = ('void test(void) {\n    RECOMP_REGS_LOCALS\n'
                '    fp_push(*(float*)&MEM32(ecx)); /* 0x00000001: fld dword ptr [ecx] */\n'
                '    _fpu_cmp = FPU_CMP(_st[0], 0.0); /* 0x00000002: ftst */\n'
                '    { float _v = (float)fp_pop(); *(float*)ADDR(eax) = _v; } /* 0x00000003: fstp dword ptr [eax] */\n'
                '    return;\n}\n')
        result, _ = lower(f, body, other_entries=set())
        self.assertIn('_fpu_cmp = FPU_CMP(_x87_local_0, 0.0)', result)

    def test_direct_call_requires_proven_void_summary(self):
        f = Function(1, blocks={1: block(1, [ins(1, 'call', target=0x100),
                                               ins(2, 'fld', mem=True), ins(3, 'fstp', mem=True),
                                               ins(4, 'ret')])})
        with self.assertRaisesRegex(Rejected, 'callee summary unavailable'):
            analyze(f)
        self.assertEqual(analyze(f, call_summaries={0x100: 0}).returns, frozenset({0}))
        g = Function(1, blocks={1: block(1, [ins(1, 'fld', mem=True),
                                               ins(2, 'call', target=0x100), ins(3, 'ret')])})
        self.assertEqual(analyze(g, call_summaries={0x100: 0}).returns, frozenset({1}))
        from x87_call_summary import ZeroEffect
        self.assertEqual(analyze(g, call_summaries={0x100: ZeroEffect(7)}).returns, frozenset({1}))
        with self.assertRaisesRegex(Rejected, 'callee may overflow'):
            analyze(g, call_summaries={0x100: ZeroEffect(8)})
        from x87_call_summary import FloatEffect
        h = Function(1, blocks={1: block(1, [ins(1, 'call', target=0x100), ins(2, 'ret')])})
        self.assertEqual(analyze(h, call_summaries={0x100: FloatEffect(range(8))}).returns, frozenset({1}))

    def test_overlapping_instruction_does_not_redirect_internal_cfg(self):
        first = ins(1, 'fld', mem=True)
        first.size = 3
        f = Function(1, blocks={1: block(1, [first, ins(4, 'fstp', mem=True), ins(5, 'ret')])})
        self.assertEqual(analyze(f, other_entries={2}).returns, frozenset({0}))

    def test_known_mid_instruction_entry_is_rejected(self):
        f = Function(0x006A3349, blocks={0x006A3349: block(0x006A3349, [ins(0x006A3349, 'ret')])})
        with self.assertRaisesRegex(Rejected, 'middle of another decoded instruction'):
            analyze(f)

    def test_overlap_does_not_allow_external_successor(self):
        f = Function(1, blocks={1: block(1, [ins(1, 'jmp', target=5)], [5])})
        with self.assertRaisesRegex(Rejected, 'external or unknown successor'):
            analyze(f, other_entries={5})


if __name__ == '__main__':
    unittest.main()
