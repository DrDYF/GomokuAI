import unittest

import numpy as np

from experiments.neural.parity import compare


class ParityTest(unittest.TestCase):
    def test_agreement_and_near_tie_are_separate(self):
        ref = np.zeros(225)
        ref[27],ref[28] = 4,4-1e-6
        a = compare([],ref,ref,2e-5,0)
        self.assertEqual((a["ok"], a["top"], a["py_top"]), (True,"same",[12,1]))
        b = ref.copy()
        b[28] += 2e-6
        out = compare([],ref,b,2e-5,0)
        self.assertEqual((out["ok"],out["top"],out["cpp_top"]), (True,"near_tie",[13,1]))

    def test_occupied_logit_checked_but_excluded_from_choice(self):
        ref = np.zeros(225)
        ref[31] = 12
        other = ref.copy()
        other[31] += .01
        a = compare([[1,2]],ref,other,1e-6,0)
        self.assertEqual((a["ok"],a["bad_cells"],a["py_top"],a["worst_xy"]), (False,1,[0,0],[1,2]))

    def test_true_top_mismatch_and_invalid_native_payload(self):
        ref = np.zeros(225)
        ref[18] = 7
        b = np.zeros(225)
        b[19] = 7
        a = compare([],ref,b,2e-5,0)
        self.assertEqual((a["ok"],a["top"],a["bad_cells"]), (False,"mismatch",2))
        for bad in (np.zeros(224), np.full(225,np.nan)):
            with self.assertRaises(ValueError): compare([],ref,bad,0,0)
        with self.assertRaises(ValueError): compare([],ref,ref,np.inf,0)
