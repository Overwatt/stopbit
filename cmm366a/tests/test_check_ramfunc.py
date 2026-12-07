#!/usr/bin/env python3
"""tools/check_ramfunc.py: RAM code that reaches into flash is found. Prints 'ok'."""
import os, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import check_ramfunc as cr  # noqa: E402

LO, HI = 0x20000000, 0x20000020
GOOD = """
20000000 <wait_done>:
20000000:\t4b03      \tldr\tr3, [pc, #12]\t@ (20000010 <wait_done+0x10>)
20000002:\t68da      \tldr\tr2, [r3, #12]
20000004:\td1fc      \tbne.n\t20000000 <wait_done>
20000006:\tf000 f803 \tbl\t20000010 <ring_get>
2000000a:\tb113      \tcbz\tr3, 20000012 <ring_get+0x2>
2000000c:\tf023 0302 \tbic.w\tr3, r3, #2
20000010:\t4770      \tbx\tlr
20000014:\t40023c00 \t.word\t0x40023c00
"""


class T(unittest.TestCase):
    def test_good(self):
        self.assertEqual(cr.problems(GOOD, LO, HI), [])

    def test_calls_into_flash(self):
        bad = GOOD + "20000018:\tf7ff fffe \tbl\t08001234 <board_us>\n"
        self.assertEqual(len(cr.problems(bad, LO, HI)), 1)

    def test_branch_out_of_range(self):
        bad = GOOD + "2000001a:\tb113      \tcbz\tr3, 20000100 <x>\n"
        self.assertEqual(len(cr.problems(bad, LO, HI)), 1)

    def test_loads_a_flash_address(self):
        bad = GOOD + "2000001c:\t0800c2a1 \t.word\t0x0800c2a1\n"
        self.assertEqual(len(cr.problems(bad, LO, HI)), 1)


if __name__ == "__main__":
    r = unittest.main(exit=False, verbosity=0).result
    if r.wasSuccessful():
        print("ok")
    sys.exit(0 if r.wasSuccessful() else 1)
