#!/usr/bin/env python3
"""tools/check_ramfunc.py: RAM code that reaches into flash is found. Prints 'ok'."""
import os, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import check_ramfunc as cr  # noqa: E402

LO, HI = 0x20000000, 0x20000030
# Verbatim from `arm-none-eabi-objdump -d -j .data` of a build's RAM range (tab-separated),
# with a literal pool (.word) after SysTick_Handler.
GOOD = """
20000000 <SysTick_Handler>:
20000000:	4a02      	ldr	r2, [pc, #8]	@ (2000000c <SysTick_Handler+0xc>)
20000002:	6813      	ldr	r3, [r2, #0]
20000004:	3301      	adds	r3, #1
20000006:	6013      	str	r3, [r2, #0]
20000008:	4770      	bx	lr
2000000a:	bf00      	nop
2000000c:	2000e008 	.word	0x2000e008

20000010 <ring_get>:
20000010:	4603      	mov	r3, r0
20000012:	2000      	movs	r0, #0
20000014:	b530      	push	{r4, r5, lr}
20000016:	4282      	cmp	r2, r0
20000018:	d005      	beq.n	20000026 <ring_get+0x16>
2000001a:	885d      	ldrh	r5, [r3, #2]
2000001c:	881c      	ldrh	r4, [r3, #0]
2000001e:	b2ad      	uxth	r5, r5
20000020:	b2a4      	uxth	r4, r4
20000022:	42a5      	cmp	r5, r4
20000024:	d100      	bne.n	20000028 <ring_get+0x18>
20000026:	bd30      	pop	{r4, r5, pc}
20000028:	885c      	ldrh	r4, [r3, #2]
2000002a:	689d      	ldr	r5, [r3, #8]
2000002c:	b2a4      	uxth	r4, r4
2000002e:	5d2c      	ldrb	r4, [r5, r4]
"""
HANDLERS = {n: 0x20000000 for n in cr.HANDLERS}


class T(unittest.TestCase):
    def test_good(self):
        self.assertIn(".word", GOOD)
        self.assertEqual(cr.problems(GOOD, LO, HI), [])

    def test_calls_into_flash(self):
        bad = GOOD + "20000018:\tf7ff fffe \tbl\t08001234 <board_us>\n"
        self.assertEqual(len(cr.problems(bad, LO, HI)), 1)

    def test_call_through_a_veneer(self):
        # the veneer sits inside the range: the target is in range, its name gives it away
        bad = GOOD + "20000018:\tf7ff fffe \tbl\t20000020 <__board_us_veneer>\n"
        self.assertEqual(len(cr.problems(bad, LO, HI)), 1)

    def test_branch_out_of_range(self):
        bad = GOOD + "2000001a:\tb113      \tcbz\tr3, 20000100 <x>\n"
        self.assertEqual(len(cr.problems(bad, LO, HI)), 1)

    def test_loads_a_flash_address(self):
        bad = GOOD + "2000001c:\t0800c2a1 \t.word\t0x0800c2a1\n"
        self.assertEqual(len(cr.problems(bad, LO, HI)), 1)

    def test_handlers(self):
        self.assertEqual(cr.handler_problems(HANDLERS, LO, HI), [])
        out = dict(HANDLERS, USART3_IRQHandler=0x08001000)
        self.assertEqual(len(cr.handler_problems(out, LO, HI)), 1)
        gone = {k: v for k, v in HANDLERS.items() if k != "SysTick_Handler"}
        self.assertEqual(len(cr.handler_problems(gone, LO, HI)), 1)

    def test_no_word_is_refused(self):
        no_word = "\n".join(l for l in GOOD.splitlines() if ".word" not in l)
        self.assertEqual(len(cr.check(no_word, HANDLERS, LO, HI)), 1)
        self.assertEqual(cr.check(GOOD, HANDLERS, LO, HI), [])


if __name__ == "__main__":
    r = unittest.main(exit=False, verbosity=0).result
    if r.wasSuccessful():
        print("ok")
    sys.exit(0 if r.wasSuccessful() else 1)
