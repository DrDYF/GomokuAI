import hashlib
import json
from pathlib import Path
import tempfile
import unittest

import numpy as np

from arena.pool import family_key
from experiments.neural import model
from experiments.neural import train as training


HISTORY = ((7, 7), (8, 7), (6, 6), (5, 5), (6, 5))
SECOND = ((7, 7), (5, 8), (9, 9), (5, 6))
THIRD = ((8, 7), (7, 7), (10, 7), (8, 8))


def target():
    y = np.zeros(225, np.float32)
    y[33:35] = [.8, .2]
    return y


def dataset(folder):
    folder.mkdir()
    rows = []
    for h in (HISTORY, SECOND, THIRD):
        for hist in (h, h+((11, 5),)):
            rows.append(dict(family=family_key(hist), history=hist, policy=target().tolist(),
                             side=("black", "white")[len(hist) % 2]))
    data = "".join(json.dumps(r)+"\n" for r in rows).encode()
    (folder/"samples.jsonl").write_bytes(data)
    (folder/"dataset.json").write_text(json.dumps(dict(schema=1, kind="katagomo-policy-dataset", count=len(rows),
                                                       samples_sha256=hashlib.sha256(data).hexdigest())))


class TrainTest(unittest.TestCase):
    def test_planes_geometry_and_binary_contract(self):
        x = model.encode(HISTORY)
        self.assertEqual(x.shape, (5, 15, 15))
        self.assertEqual((x[0,7,8], x[1,7,7], x[2,5,6], x[3].sum(), x[4].sum()), (1,1,1,0,225))
        black = model.encode(HISTORY[:4])
        self.assertEqual((black[0,7,7], black[3].sum()), (1,225))
        occupied = model.encode([])
        self.assertEqual((occupied[3,0,0], occupied[:3].sum()), (1,0))
        w = {k: np.zeros(s, dtype=np.float32) for k,s in model.SHAPES.items()}
        w["W1"][1,0,3,0] = 2
        w["W2"][5,1,0,1] = 3
        w["W3"][5] = .5
        w["b3"][0] = .15
        result = model.logits(w, black)
        self.assertAlmostEqual(float(result[8,9]), 3.15, places=5)
        self.assertAlmostEqual(float(result[7,9]), .15, places=5)
        with tempfile.TemporaryDirectory() as td:
            path = Path(td)/"policy.bin"
            model.write_weights(path,w)
            self.assertEqual(path.stat().st_size, 6412)
            np.testing.assert_array_equal(model.logits(model.load_weights(path), black), result)
            with self.assertRaises(FileExistsError): model.write_weights(path,w)
            raw = path.read_bytes()
            for bad in (raw+b"x", b"X"+raw[1:], raw[:-4]+np.array(np.nan, "<f4").tobytes()):
                path.write_bytes(bad)
                with self.assertRaises(ValueError): model.load_weights(path)

    def test_mask_and_gradients_against_finite_differences(self):
        x, y = model.encode(HISTORY)[None], target()[None]
        w = model.initialize(123)
        _, p, g = model.batch(w, x, y, gradient=True)
        self.assertAlmostEqual(float(p.sum()), 1, places=5)
        self.assertTrue(all(p[0,b*15+a] == 0 for a,b in HISTORY))
        for name in ("W1", "W2", "W3", "b2"):
            idx = np.unravel_index(np.abs(g[name]).argmax(), g[name].shape)
            old = w[name][idx].copy()
            w[name][idx] = old + .001
            hi = model.batch(w,x,y)[0][0]
            w[name][idx] = old - .001
            lo = model.batch(w,x,y)[0][0]
            w[name][idx] = old
            self.assertAlmostEqual(float(g[name][idx]), float(hi-lo)/.002, delta=.003)

    def test_d4_aligns_features_history_and_targets(self):
        x = model.encode(HISTORY)
        y = x[2].copy()
        seen = set()
        for sym in range(8):
            tx = training.transform(x, sym)
            ty = training.transform(y, sym)
            np.testing.assert_array_equal(tx[2], ty)
            seen.add(tx.tobytes())
        self.assertEqual(len(seen), 8)

    def test_group_aliases_not_split_across_train_and_validation(self):
        alias = list(HISTORY)
        alias[0], alias[4] = alias[4], alias[0]
        alias = tuple((y+1,14-x) for x,y in alias)
        def make(h): return training.Sample(family_key(h),tuple(h),target())
        self.assertNotEqual(make(HISTORY).family, make(alias).family)
        rows = [make(h) for h in (HISTORY, alias, SECOND, THIRD)]
        for seed in range(6):
            train,val,split = training.split_samples(rows,seed,.5)
            self.assertTrue({s.family for s in train}.isdisjoint(s.family for s in val))
            groups = split["validation_groups"] + split["training_groups"]
            self.assertTrue(any({rows[0].family, rows[1].family} <= set(g) for g in groups))
        with self.assertRaisesRegex(ValueError, "不足两个"):
            training.split_samples(rows[:2],1,.5)

    def test_training_best_checkpoint_repeatability_and_bad_data(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            d = root/"dataset"
            dataset(d)
            a = training.train(d,root/"t1",seed=13,epochs=3,batch_size=3)
            b = training.train(d,root/"t2",seed=13,epochs=3,batch_size=3)
            self.assertEqual(a["policy_sha256"], b["policy_sha256"])
            self.assertEqual(a["trainable_parameters"], 1601)
            curve = a["epochs_log"]
            best = min(curve, key=lambda e: e["validation_family_mean"]["cross_entropy"])
            self.assertEqual(best["epoch"], a["selected_epoch"])
            export = model.load_weights(root/"t1/policy.bin")
            self.assertFalse(np.array_equal(export["W1"], model.initialize(13)["W1"]))
            with self.assertRaises(FileExistsError): training.train(d,root/"t1")
            path = d/"samples.jsonl"
            original = path.read_bytes()
            path.write_bytes(original + b" ")
            with self.assertRaises(ValueError): training.train(d,root/"bad")
            r = json.loads(original.splitlines()[0])
            x,y = r["history"][0]
            r["policy"] = [0.]*225
            r["policy"][y*15+x] = 1.
            path.write_text(json.dumps(r)+"\n")
            with self.assertRaisesRegex(ValueError, "策略分布非法"): training.train(d,root/"bad")
            self.assertFalse((root/"bad").exists())


if __name__ == "__main__":
    unittest.main()
