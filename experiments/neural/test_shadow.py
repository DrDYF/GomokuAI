import unittest
from unittest.mock import patch

from experiments.neural import shadow
from experiments.neural.compare import short_refutation


def raw(grid):
    return "\n".join(["symmetry 0","whiteWin 0.55","whiteLoss 0.40","noResult 0.05","policy",
                      *[" ".join(row) for row in grid],"policyPass NAN"])


class ShadowTest(unittest.TestCase):
    def test_independent_short_refutations(self):
        first=[[5,7],[0,0],[6,7],[2,0],[7,7]]
        self.assertIsNotNone(short_refutation(first,(0,2)).get("black_fork"))
        with_four=first+[[0,2],[8,7]]
        self.assertIn(short_refutation(with_four,(1,2))["black_win_now"],((4,7),(9,7)))
        counter=[[5,7],[0,0],[6,7],[1,0],[7,7],[2,0],[12,12]]
        self.assertIsNone(short_refutation(counter,(3,0)))

    def test_policy_coordinates_and_value_perspective(self):
        grid=[["0"]*15 for _ in range(15)]
        grid[2][10]="NAN"
        grid[8][3]="1"
        v,m=shadow.prediction(raw(grid),[[10,2]])
        self.assertAlmostEqual(v,.15)
        self.assertNotIn((10,2),m)
        self.assertEqual(max(m,key=m.get),(3,8))
        with self.assertRaises(ValueError): shadow.prediction(raw(grid),[[3,8]])
        with self.assertRaises(ValueError): shadow.prediction(raw(grid[:-1]),[])
        with self.assertRaises(ValueError): shadow.prediction(raw(grid).replace("0.55","nan"),[])

    def test_same_move_not_evaluated_twice(self):
        case=dict(history=[[7,7]],played=[8,7])
        with patch.object(shadow,"replay_position",side_effect=[(.1,{(8,7):1}),(.3,{})]) as mock:
            result=shadow.evaluate(None,case)
            self.assertEqual((result["delta_white_value"],result["played_rank"],mock.call_count),(0,1,2))

    def test_masked_played_move_and_terminal_side(self):
        history=[[0,0],[5,7],[2,0],[6,7],[4,0],[7,7],[6,0],[8,7],[1,3]]
        with patch.object(shadow,"replay_position",side_effect=[(.1,{(9,7):1}),(-.75,{})]) as mock:
            result=shadow.evaluate(None,dict(history=history,played=[12,8]))
            self.assertIsNone(result["played_rank"])
            self.assertEqual(result["delta_white_value"],1.75)
            self.assertEqual(mock.call_count,2)
