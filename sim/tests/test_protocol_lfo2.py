"""LFO 2's wire (sim/protocol.py lf2_*; core/mod/rytm_lfo2.h): 0D's three forms byte for byte (the same bytes as the core's
test, core/tests/test_rytm_lfo2.cpp), and op 07's answer with and without LFO 2's 4 bytes.

    cd sim/tests && PYTHONPATH=.. python3 -m unittest test_protocol_lfo2
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import protocol as P  # noqa: E402


class Lfo2Wire(unittest.TestCase):
    def test_words(self):
        self.assertEqual([P.lf2_word(0, 6), P.lf2_word(3, 127), P.lf2_word(4, 0), P.lf2_word(4, -64), P.lf2_word(7, 63)],
                         [0x0600, 0x7F00, 0x4000, 0, 0x7F00])

    def test_forms(self):
        self.assertEqual(P.lf2_off().hex(" "), "f0 7d 52 54 5a 01 0d 00 f7")
        pitch = [6, 1, 0, 10, 32, 0, 0, 24]
        self.assertEqual(list(P.lf2_one(5, 3, pitch)),
                         [0xF0, 0x7D, 0x52, 0x54, 0x5A, 0x01, 0x0D, 0x01, 5, 3, 6, 0, 1, 0, 0, 0, 10, 0, 96, 0, 64, 0, 0, 0, 88, 0, 0xF7])
        k = P.lf2_kit(127, {1: [23, 6, 4, 41, -64, 63, 127, -64], 12: [0, 0, 0, 9, 0, 0, 0, 1], 7: [1, 1, 1, 127, 10, 10, 10, 10]})
        self.assertEqual(len(k), 7 + 5 + 32)
        self.assertEqual(list(k[6:11]), [0x0D, 2, 127, 2, 1 << 5])
        self.assertEqual(list(k[11:27]), [23, 0, 6, 0, 4, 0, 41, 0, 0, 0, 127, 0, 127, 0, 0, 0])
        self.assertEqual(P.lf2_kit(9, {}).hex(" "), "f0 7d 52 54 5a 01 0d 02 09 00 00 f7")

    def test_status(self):
        old = bytes([3, 0, 0, 0, 0, 0, 0, 0])
        self.assertIsNone(P.decode_pm_status(old)["lf2"])
        self.assertEqual(P.decode_pm_status(old[:7])["morph_parts"], None)
        self.assertIsNone(P.decode_pm_status(old + bytes([1, 0])))
        st = P.decode_pm_status(old + bytes([1 | 4 | 8 | 16, 0x05, 0x20, 0]))
        self.assertEqual(st["slots"], 3)
        self.assertEqual(st["lf2"], dict(flags=29, mask=0x05 | 0x20 << 7, why=0))


if __name__ == "__main__":
    unittest.main()
